// Matter devices in the smart-home plugin (D-066): adding and removing them in the settings, switching and dimming them.
//
// A tile names a device by node id and endpoint, which are no secrets. The keys of DeckPult's own Matter fabric are in the
// setting `_matter`, which stays between this plugin and the app's settings store (the Keychain on a Mac).
import type { MatterController, MatterControllerOptions, MatterState } from "../../plugin-host/src/matter.js";
import type { EncoderActionEvent, KeyActionEvent, PluginActionDef, PluginContext, SchemaField, TileTarget } from "../../plugin-host/src/sdk.js";

export type OpenMatter = (options: MatterControllerOptions) => Promise<MatterController>;

export const openMatterController: OpenMatter = async (options) =>
  (await import("../../plugin-host/src/matter-controller.js")).createMatterController(options);

export const MATTER_ACTION: PluginActionDef = {
  id: "matter_toggle",
  name: "Matter device toggle / dimmer",
  description: "Switch a Matter device; drag encoder to dim",
  isWidget: true,
  supportsEncoder: true,
  params: [
    { key: "nodeId", label: "Matter Node ID (from the plugin settings)", type: "text", required: true, placeholder: "1" },
    { key: "endpoint", label: "Endpoint", type: "number", defaultValue: 1 },
  ],
};

export const MATTER_SETTINGS: SchemaField[] = [
  { key: "matterPairingCode", label: "Add a Matter device: its pairing code", type: "text", once: true, placeholder: "1234-567-8901" },
  { key: "matterRemove", label: "Remove a Matter device: its node ID", type: "text", once: true, placeholder: "1" },
  { key: "matterStatus", label: "Matter status", type: "text", readOnly: true },
  { key: "matterDevices", label: "Matter devices (node ID / endpoint, name)", type: "textarea", readOnly: true },
];

const TEXT = {
  adding: "Looking for the device. This can take a minute.",
  added: (names: string) => `Added: ${names}`,
  nothingToSwitch: "The device has nothing to switch, so it was not added.",
  addFailed: "The device was not added. Check the code, put the device into pairing mode again and try once more.",
  removing: "Removing the device.",
  removed: "The device was removed.",
  removeFailed: "The device was not removed. Check the node ID.",
  on: "On",
  off: "Off",
  noAnswer: "No answer",
};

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
    ctx.saveSettings({ matterPairingCode: "", matterRemove: "", matterStatus: code ? TEXT.adding : TEXT.removing });
    this.orders = this.orders.then(async () => {
      if (code) await this.order("adding", TEXT.addFailed, async (c) => {
        const added = await c.commission(code);
        return added.length ? TEXT.added(added.map((d) => d.name).join(", ")) : TEXT.nothingToSwitch;
      });
      if (nodeId) await this.order("removing", TEXT.removeFailed, async (c) => {
        await c.remove(nodeId);
        return TEXT.removed;
      });
    });
  }

  async appear(ev: KeyActionEvent): Promise<void> {
    this.tiles.set(keyOf(ev), ev);
    const t = target(ev);
    if (!t || !this.inUse) return;
    try {
      this.show(ev, (await this.open()).state(t.nodeId, t.endpoint));
    } catch {
      // Not connected yet: the first report fills the tile.
    }
  }

  disappear(ev: KeyActionEvent): void {
    this.tiles.delete(keyOf(ev));
  }

  async toggle(ev: KeyActionEvent): Promise<void> {
    await this.command(ev, (c, t) => c.toggle(t.nodeId, t.endpoint));
  }

  async turn(ev: EncoderActionEvent): Promise<void> {
    await this.command(ev, async (c, t) => {
      const key = `${t.nodeId}/${t.endpoint}`;
      const aim = (from: number) => this.dimming.set(key, Math.max(0, Math.min(100, from + ev.delta * 10)));
      const pending = this.dimming.get(key);
      if (pending !== undefined) {
        aim(pending);
        return undefined; // The turn before this one sends it.
      }
      let state = c.state(t.nodeId, t.endpoint);
      if (state.percent === undefined) return state; // Nothing to dim.
      aim(state.on ? state.percent : 0);
      try {
        for (let sent: number | undefined; sent !== this.dimming.get(key); ) {
          sent = this.dimming.get(key)!;
          state = await c.setLevel(t.nodeId, t.endpoint, sent);
        }
      } finally {
        this.dimming.delete(key);
      }
      return state;
    });
  }

  private async command(
    ev: KeyActionEvent,
    run: (c: MatterController, t: { nodeId: string; endpoint: number }) => Promise<MatterState | undefined>,
  ): Promise<void> {
    const t = target(ev);
    if (!t || !this.inUse) return;
    try {
      const state = await run(await this.open(), t);
      if (state) this.show(ev, state);
    } catch (e) {
      this.warn("switching", e);
      this.ctx.setTile({ deviceId: ev.deviceId, pageId: ev.pageId, keyId: ev.keyId, valueText: TEXT.noAnswer });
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
          const t = target(ev);
          if (t?.nodeId === nodeId && t.endpoint === endpoint) this.show(ev, state);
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
      valueText: !state.on ? TEXT.off : state.percent === undefined ? TEXT.on : `${state.percent}%`,
      ...(state.percent === undefined ? {} : { progress: state.on ? state.percent / 100 : 0 }),
    });
  }

  private warn(what: string, e: unknown): void {
    this.ctx.log("warn", `Matter, ${what}: ${e instanceof Error ? e.message : String(e)}`);
  }
}
