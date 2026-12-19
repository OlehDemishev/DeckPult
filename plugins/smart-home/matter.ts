// Matter devices in the smart-home plugin (D-066): adding and removing them in the settings, switching and dimming them.
//
// A tile names a device by node id and endpoint, which are no secrets. The keys of DeckPult's own Matter fabric are in the
// setting `_matter`, which stays between this plugin and the app's settings store (the Keychain on a Mac).
import type { MatterController, MatterControllerOptions, MatterState } from "../../plugin-host/src/matter.js";
import type { EncoderActionEvent, KeyActionEvent, PluginActionDef, PluginContext, SchemaField, TileTarget } from "../../plugin-host/src/sdk.js";
import en from "../../i18n/en.json" with { type: "json" };

/** English until `fix/plugin-i18n` is in: then manifest texts are the keys themselves, and all others go through `ctx.t`. */
const t = (key: keyof typeof en, params: Record<string, string> = {}) =>
  en[key].replace(/\{(\w+)\}/g, (placeholder, name: string) => params[name] ?? placeholder);

export type OpenMatter = (options: MatterControllerOptions) => Promise<MatterController>;

export const openMatterController: OpenMatter = async (options) =>
  (await import("../../plugin-host/src/matter-controller.js")).createMatterController(options);

export const MATTER_ACTION: PluginActionDef = {
  id: "matter_toggle",
  name: t("plugin.smart-home.action.matter_toggle.name"),
  description: t("plugin.smart-home.action.matter_toggle.desc"),
  isWidget: true,
  supportsEncoder: true,
  params: [
    { key: "nodeId", label: t("plugin.smart-home.action.matter_toggle.param.nodeId.label"), type: "text", required: true, placeholder: t("plugin.smart-home.action.matter_toggle.param.nodeId.placeholder") },
    { key: "endpoint", label: t("plugin.smart-home.action.matter_toggle.param.endpoint.label"), type: "number", defaultValue: 1 },
  ],
};

export const MATTER_SETTINGS: SchemaField[] = [
  { key: "matterPairingCode", label: t("plugin.smart-home.setting.matterPairingCode.label"), type: "text", once: true, placeholder: t("plugin.smart-home.setting.matterPairingCode.placeholder") },
  { key: "matterRemove", label: t("plugin.smart-home.setting.matterRemove.label"), type: "text", once: true, placeholder: t("plugin.smart-home.setting.matterRemove.placeholder") },
  { key: "matterStatus", label: t("plugin.smart-home.setting.matterStatus.label"), type: "text", readOnly: true },
  { key: "matterDevices", label: t("plugin.smart-home.setting.matterDevices.label"), type: "textarea", readOnly: true },
];

const keyOf = (t: TileTarget) => `${t.deviceId}/${t.pageId}/${t.keyId}`;

function target(ev: KeyActionEvent): { nodeId: string; endpoint: number } | undefined {
  const nodeId = String(ev.params.nodeId ?? "").trim();
  return nodeId ? { nodeId, endpoint: Number(ev.params.endpoint ?? 1) || 1 } : undefined;
}

export class MatterDevices {
  private readonly tiles = new Map<string, KeyActionEvent>();
  private ctx!: PluginContext;
  private controller?: Promise<MatterController>;
  /** Adding and removing, one after the other. */
  private orders: Promise<void> = Promise.resolve();
  /** Brightness an encoder is on its way to, per device. A quick turn sends only where it ended up. */
  private readonly dimming = new Map<string, number>();

  constructor(private readonly openController: OpenMatter) {}

  start(ctx: PluginContext): void {
    this.ctx = ctx;
    // Devices were added before: connect now, so that tiles show their state and the first press is quick.
    if (this.inUse) void this.open().then((c) => this.list(c), (e) => this.warn("starting", e));
    this.settingsChanged(ctx);
  }

  async stop(): Promise<void> {
    const controller = this.controller;
    this.controller = undefined;
    await (await controller?.catch(() => undefined))?.close();
  }

  /** The editor saved: is there an order for us? */
  settingsChanged(ctx: PluginContext): void {
    const settings = ctx.getSettings();
    const code = String(settings.matterPairingCode ?? "").trim();
    const nodeId = String(settings.matterRemove ?? "").trim();
    if (!code && !nodeId) return;
    // Taken. Whoever has the code can take over a device in pairing mode, so it does not stay in the settings either.
    ctx.saveSettings({ matterPairingCode: "", matterRemove: "", matterStatus: code ? t("plugin.smart-home.matter.adding") : t("plugin.smart-home.matter.removing") });
    this.orders = this.orders.then(async () => {
      if (code) await this.order("adding", t("plugin.smart-home.matter.add_failed"), async (c) => {
        const added = await c.commission(code);
        return added.length ? t("plugin.smart-home.matter.added", { names: added.map((d) => d.name).join(", ") }) : t("plugin.smart-home.matter.nothing_to_switch");
      });
      if (nodeId) await this.order("removing", t("plugin.smart-home.matter.remove_failed"), async (c) => {
        await c.remove(nodeId);
        return t("plugin.smart-home.matter.removed");
      });
    });
  }

  async appear(ev: KeyActionEvent): Promise<void> {
    this.tiles.set(keyOf(ev), ev);
    const to = target(ev);
    if (!to || !this.inUse) return;
    try {
      this.show(ev, (await this.open()).state(to.nodeId, to.endpoint));
    } catch {
      // Not connected yet: the first report fills the tile.
    }
  }

  disappear(ev: KeyActionEvent): void {
    this.tiles.delete(keyOf(ev));
  }

  async toggle(ev: KeyActionEvent): Promise<void> {
    await this.command(ev, (c, to) => c.toggle(to.nodeId, to.endpoint));
  }

  async turn(ev: EncoderActionEvent): Promise<void> {
    await this.command(ev, async (c, to) => {
      const key = `${to.nodeId}/${to.endpoint}`;
      const aim = (from: number) => this.dimming.set(key, Math.max(0, Math.min(100, from + ev.delta * 10)));
      const pending = this.dimming.get(key);
      if (pending !== undefined) {
        aim(pending);
        return undefined; // The turn before this one sends it.
      }
      let state = c.state(to.nodeId, to.endpoint);
      if (state.percent === undefined) return state; // Nothing to dim.
      aim(state.on ? state.percent : 0);
      try {
        for (let sent: number | undefined; sent !== this.dimming.get(key); ) {
          sent = this.dimming.get(key)!;
          state = await c.setLevel(to.nodeId, to.endpoint, sent);
        }
      } finally {
        this.dimming.delete(key);
      }
      return state;
    });
  }

  private async command(
    ev: KeyActionEvent,
    run: (c: MatterController, to: { nodeId: string; endpoint: number }) => Promise<MatterState | undefined>,
  ): Promise<void> {
    const to = target(ev);
    if (!to || !this.inUse) return;
    try {
      const state = await run(await this.open(), to);
      if (state) this.show(ev, state);
    } catch (e) {
      this.warn("switching", e);
      this.ctx.setTile({ deviceId: ev.deviceId, pageId: ev.pageId, keyId: ev.keyId, valueText: t("plugin.smart-home.tile.no_answer") });
    }
  }

  private async order(what: string, failed: string, run: (c: MatterController) => Promise<string>): Promise<void> {
    try {
      const controller = await this.open();
      const status = await run(controller);
      this.list(controller);
      this.ctx.saveSettings({ matterStatus: status });
    } catch (e) {
      this.warn(what, e);
      this.ctx.saveSettings({ matterStatus: failed });
    }
  }

  /** Without a device ever added there is nothing to switch, and the library is not loaded. */
  private get inUse(): boolean {
    return this.controller !== undefined || Boolean(this.ctx.getSettings()._matter);
  }

  private open(): Promise<MatterController> {
    this.controller ??= this.openController({
      data: String(this.ctx.getSettings()._matter ?? "") || undefined,
      save: (data) => this.ctx.saveSettings({ _matter: data }),
      onChange: (nodeId, endpoint, state) => {
        for (const ev of this.tiles.values()) {
          const to = target(ev);
          if (to?.nodeId === nodeId && to.endpoint === endpoint) this.show(ev, state);
        }
      },
    }).catch((e) => {
      this.controller = undefined; // The next press tries again.
      throw e;
    });
    return this.controller;
  }

  /** Shows the devices in the settings, where the user finds the node ids for tiles. */
  private list(controller: MatterController): void {
    const devices = controller.devices().map((d) => `${d.nodeId} / ${d.endpoint}  ${d.name}`).join("\n");
    if (devices !== (this.ctx.getSettings().matterDevices ?? "")) this.ctx.saveSettings({ matterDevices: devices });
  }

  private show(ev: KeyActionEvent, state: MatterState): void {
    this.ctx.setTile({
      deviceId: ev.deviceId,
      pageId: ev.pageId,
      keyId: ev.keyId,
      toggleState: state.on,
      valueText: !state.on ? t("plugin.smart-home.tile.off") : state.percent === undefined ? t("plugin.smart-home.tile.on") : `${state.percent}%`,
      ...(state.percent === undefined ? {} : { progress: state.on ? state.percent / 100 : 0 }),
    });
  }

  private warn(what: string, e: unknown): void {
    this.ctx.log("warn", `Matter, ${what}: ${e instanceof Error ? e.message : String(e)}`);
  }
}
