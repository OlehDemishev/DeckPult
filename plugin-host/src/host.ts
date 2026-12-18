// PluginRuntime: hosts multiple DeckPultPlugin instances inside one shared JS process with fault isolation.
import type {
  DeckPultPlugin,
  HostToPluginMessage,
  PluginContext,
  PluginManifest,
  PluginToHostMessage,
  TileUpdatePayload,
} from "./sdk.js";

export type OutboundSender = (msg: PluginToHostMessage) => void;
export type LogSink = (pluginId: string, level: "info" | "warn" | "error", message: string) => void;

export class PluginRuntime {
  private readonly plugins = new Map<string, DeckPultPlugin>();
  private readonly settings = new Map<string, Record<string, unknown>>();
  private readonly contexts = new Map<string, PluginContext>();
  private readonly started = new Set<string>();

  constructor(
    private readonly send: OutboundSender,
    private readonly logger: LogSink = (id, level, msg) => {
      if (level === "error") console.error(`[plugin:${id}] ${msg}`);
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
      getSettings: () => ({ ...(this.settings.get(id) ?? {}) }),
      saveSettings: (next: Record<string, unknown>) => {
        this.settings.set(id, { ...next });
        this.send({ event: "saveSettings", pluginId: id, settings: { ...next } });
      },
      log: (level, message) => this.logger(id, level, message),
    });
  }

  manifests(): PluginManifest[] {
    return [...this.plugins.values()].map((p) => p.manifest);
  }

  async handleMessage(msg: HostToPluginMessage): Promise<void> {
    switch (msg.event) {
      case "registered": {
        for (const [id, plugin] of this.plugins) {
          const initial = msg.settings[id];
          if (initial && typeof initial === "object") this.settings.set(id, { ...initial });
          if (!this.started.has(id)) {
            this.started.add(id);
            await this.runSafe(id, () => plugin.onStart?.(this.contexts.get(id)!));
          } else if (initial) {
            await this.runSafe(id, () => plugin.onSettingsChanged?.(this.contexts.get(id)!, { ...initial }));
          }
        }
        return;
      }

      case "settingsChanged": {
        const plugin = this.plugins.get(msg.pluginId);
        if (!plugin) return;
        this.settings.set(msg.pluginId, { ...msg.settings });
        await this.runSafe(msg.pluginId, () => plugin.onSettingsChanged?.(this.contexts.get(msg.pluginId)!, { ...msg.settings }));
        return;
      }

      case "keyDown": {
        const plugin = this.plugins.get(msg.pluginId);
        if (!plugin) return;
        await this.runSafe(msg.pluginId, () => plugin.onKeyDown?.(this.contexts.get(msg.pluginId)!, msg));
        return;
      }

      case "keyUp": {
        const plugin = this.plugins.get(msg.pluginId);
        if (!plugin) return;
        await this.runSafe(msg.pluginId, () => plugin.onKeyUp?.(this.contexts.get(msg.pluginId)!, msg));
        return;
      }

      case "keyLong": {
        const plugin = this.plugins.get(msg.pluginId);
        if (!plugin) return;
        await this.runSafe(msg.pluginId, () => plugin.onKeyLong?.(this.contexts.get(msg.pluginId)!, msg));
        return;
      }

      case "encoder": {
        const plugin = this.plugins.get(msg.pluginId);
        if (!plugin) return;
        await this.runSafe(msg.pluginId, () => plugin.onEncoder?.(this.contexts.get(msg.pluginId)!, msg));
        return;
      }

      case "willAppear": {
        const plugin = this.plugins.get(msg.pluginId);
        if (!plugin) return;
        await this.runSafe(msg.pluginId, () => plugin.onWillAppear?.(this.contexts.get(msg.pluginId)!, msg));
        return;
      }

      case "willDisappear": {
        const plugin = this.plugins.get(msg.pluginId);
        if (!plugin) return;
        await this.runSafe(msg.pluginId, () => plugin.onWillDisappear?.(this.contexts.get(msg.pluginId)!, msg));
        return;
      }
    }
  }

  async stopAll(): Promise<void> {
    for (const [id, plugin] of this.plugins) {
      if (this.started.delete(id)) {
        await this.runSafe(id, () => plugin.onStop?.());
      }
    }
  }

  private async runSafe(pluginId: string, fn: () => void | Promise<void>): Promise<void> {
    try {
      await fn();
    } catch (err) {
      this.logger(pluginId, "error", err instanceof Error ? err.message : String(err));
    }
  }
}
