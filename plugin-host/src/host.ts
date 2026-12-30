// PluginRuntime: hosts multiple DeckPultPlugin instances inside one shared JS process with fault isolation.
import type {
  DeckPultPlugin,
  HostToPluginMessage,
  PluginContext,
  PluginManifest,
  PluginRequest,
  PluginToHostMessage,
  TileUpdatePayload,
} from "./sdk.js";
import { createTranslate } from "./text.js";

export type OutboundSender = (msg: PluginToHostMessage) => void;
export type LogSink = (pluginId: string, level: "info" | "warn" | "error", message: string) => void;

export class PluginRuntime {
  private readonly plugins = new Map<string, DeckPultPlugin>();
  private readonly settings = new Map<string, Record<string, unknown>>();
  private readonly contexts = new Map<string, PluginContext>();
  /** One entry per started plugin; resolves when its `onStart` is done (or failed). */
  private readonly started = new Map<string, Promise<void>>();
  /** The app names its language in `registered`, before any plugin starts. */
  private translate = createTranslate();
  private features = new Set<string>();

  constructor(
    private readonly send: OutboundSender,
    private readonly logger: LogSink = (id, level, msg) => {
      if (level !== "info") console.error(`[plugin:${id}] ${level}: ${msg}`);
    },
  ) {}

  register(plugin: DeckPultPlugin): void {
    const id = plugin.manifest.id;
    if (this.plugins.has(id)) throw new Error(`Duplicate plugin id: ${id}`);
    this.plugins.set(id, plugin);
    this.settings.set(id, {});
    this.contexts.set(id, {
      pluginId: id,
      setTile: (update: TileUpdatePayload) => this.send({ event: "setTile", ...update }),
      switchPage: (deviceId: string, pageId: string) => this.send({ event: "switchPage", deviceId, pageId }),
      holdPage: (deviceId: string, pageId: string | null) => this.send({ event: "holdPage", deviceId, pageId }),
      showRequest: (request: PluginRequest | null) => this.send({ event: "request", pluginId: id, request }),
      hostHas: (feature) => this.features.has(feature),
      showQuestions: (questions) => this.send({ event: "questions", pluginId: id, questions }),
      openQuestion: (deviceId) => this.send({ event: "openQuestion", pluginId: id, deviceId }),
      getSettings: () => ({ ...(this.settings.get(id) ?? {}) }),
      saveSettings: (changes: Record<string, unknown>) => {
        this.settings.set(id, { ...this.settings.get(id), ...changes });
        this.send({ event: "saveSettings", pluginId: id, settings: { ...changes } });
      },
      t: (key, params) => this.translate(key, params),
      log: (level, message) => this.logger(id, level, message),
    });
  }

  manifests(): PluginManifest[] {
    return [...this.plugins.values()].map((p) => p.manifest);
  }

  async handleMessage(msg: HostToPluginMessage): Promise<void> {
    switch (msg.event) {
      case "registered": {
        this.translate = createTranslate(msg.language);
        this.features = new Set(msg.features ?? []);
        const running: Promise<void>[] = [];
        // Started side by side: a plugin that hangs in `onStart` must not keep the others from starting.
        for (const [id, plugin] of this.plugins) {
          const ctx = this.contexts.get(id)!;
          const initial = msg.settings[id];
          if (initial && typeof initial === "object") this.settings.set(id, { ...initial });
          if (!this.started.has(id)) {
            const start = this.runSafe(id, () => plugin.onStart?.(ctx));
            this.started.set(id, start);
            running.push(start);
          } else if (initial) {
            running.push(this.deliver(id, (p) => p.onSettingsChanged?.(ctx, { ...initial })));
          }
        }
        await Promise.all(running);
        return;
      }
      case "settingsChanged":
        if (!this.plugins.has(msg.pluginId)) return;
        this.settings.set(msg.pluginId, { ...msg.settings });
        return this.deliver(msg.pluginId, (p, ctx) => p.onSettingsChanged?.(ctx, { ...msg.settings }));
      case "keyDown":
        return this.deliver(msg.pluginId, (p, ctx) => p.onKeyDown?.(ctx, msg));
      case "keyUp":
        return this.deliver(msg.pluginId, (p, ctx) => p.onKeyUp?.(ctx, msg));
      case "keyLong":
        return this.deliver(msg.pluginId, (p, ctx) => p.onKeyLong?.(ctx, msg));
      case "encoder":
        return this.deliver(msg.pluginId, (p, ctx) => p.onEncoder?.(ctx, msg));
      case "willAppear":
        return this.deliver(msg.pluginId, (p, ctx) => p.onWillAppear?.(ctx, msg));
      case "willDisappear":
        return this.deliver(msg.pluginId, (p, ctx) => p.onWillDisappear?.(ctx, msg));
      case "answerRequest":
        if (msg.verdict !== "allow" && msg.verdict !== "deny") return;
        return this.deliver(msg.pluginId, (p, ctx) =>
          p.onRequestAnswer?.(ctx, { requestId: String(msg.requestId), verdict: msg.verdict }),
        );
    }
  }

  /**
   * Hands one event to its plugin once `onStart` is done: the app sends `willAppear` right after `registered`, and a
   * plugin that is still starting would drop it. Events wait on the same promise, so they keep their order.
   */
  private async deliver(id: string, fn: (plugin: DeckPultPlugin, ctx: PluginContext) => void | Promise<void>): Promise<void> {
    const plugin = this.plugins.get(id);
    const start = this.started.get(id);
    if (!plugin || !start) return;
    await start;
    await this.runSafe(id, () => fn(plugin, this.contexts.get(id)!));
  }

  async stopAll(): Promise<void> {
    for (const [id, plugin] of this.plugins) {
      if (this.started.delete(id)) {
        await this.runSafe(id, () => plugin.onStop?.());
      }
    }
  }

  private async runSafe(pluginId: string, fn: () => void | Promise<void> | undefined): Promise<void> {
    try {
      await fn();
    } catch (err) {
      this.logger(pluginId, "error", err instanceof Error ? err.message : String(err));
    }
  }
}
