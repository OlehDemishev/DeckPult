// Lamps and sockets with Tuya inside (LSC and others) in the smart-home plugin: over the local network only (D-067).
//
// Ids, addresses and keys are in the setting `_tuya`, which stays between this plugin and the app's settings store (the
// Keychain on a Mac). The editor's lamp wizard gives orders in `tuyaOrder` and reads `tuyaLamps`, which holds no keys.
import type { EncoderActionEvent, KeyActionEvent, PluginActionDef, PluginContext, SchemaField } from "../../plugin-host/src/sdk.js";
import type { TextKey } from "../../plugin-host/src/text.js";
import { fetchTuyaKeys, TUYA_REGIONS, TuyaCloudError, type CloudAccess, type CloudDevice, type CloudProblem, type TuyaRegion } from "./tuya-cloud.js";
import { openTuya, TuyaError, type TuyaConnection, type TuyaHandlers, type TuyaTarget } from "./tuya-connection.js";
import { discoverTuya, type TuyaDiscovery } from "./tuya-discovery.js";
import { Lamp, tileColour, type LampState } from "./lamp.js";
import { isTuyaVersion, TUYA_VERSIONS, type Announcement, type Dps, type TuyaVersion } from "./tuya-protocol.js";

export interface TuyaDriver {
  open(to: TuyaTarget, on: TuyaHandlers): Promise<TuyaConnection>;
  discover(onFound: (a: Announcement) => void, onError: (code: string) => void): TuyaDiscovery;
  fetchKeys(access: CloudAccess): Promise<CloudDevice[]>;
  /** How long a search takes, and the wait before a lost lamp is tried again. */
  searchMs: number;
  retryMs: number;
}

export const localTuya: TuyaDriver = { open: openTuya, discover: discoverTuya, fetchKeys: fetchTuyaKeys, searchMs: 12_000, retryMs: 5_000 };

const COLOURS: Record<string, { hue: number; label: TextKey }> = {
  red: { hue: 0, label: "plugin.smart-home.colour.red" },
  orange: { hue: 28, label: "plugin.smart-home.colour.orange" },
  yellow: { hue: 52, label: "plugin.smart-home.colour.yellow" },
  green: { hue: 120, label: "plugin.smart-home.colour.green" },
  cyan: { hue: 180, label: "plugin.smart-home.colour.cyan" },
  blue: { hue: 225, label: "plugin.smart-home.colour.blue" },
  purple: { hue: 275, label: "plugin.smart-home.colour.purple" },
  pink: { hue: 325, label: "plugin.smart-home.colour.pink" },
};

const CLOUD_TEXTS: Record<CloudProblem, TextKey> = {
  wrong_access: "plugin.smart-home.lamps.cloud_wrong_access",
  no_permission: "plugin.smart-home.lamps.cloud_no_permission",
  offline: "plugin.smart-home.lamps.cloud_offline",
  refused: "plugin.smart-home.lamps.cloud_refused",
};

const LAMP_PARAM: SchemaField = {
  key: "deviceId", label: "plugin.smart-home.param.lamp", type: "select", required: true, optionsFrom: "tuyaLamps",
};
const action = (id: string, name: TextKey, description: TextKey, params: SchemaField[], supportsEncoder = true): PluginActionDef => ({
  id, name, description, isWidget: true, supportsEncoder, params,
});

export const TUYA_ACTIONS: PluginActionDef[] = [
  action("tuya_toggle", "plugin.smart-home.action.tuya_toggle.name", "plugin.smart-home.action.tuya_toggle.desc", [LAMP_PARAM]),
  action("tuya_brightness", "plugin.smart-home.action.tuya_brightness.name", "plugin.smart-home.action.tuya_brightness.desc", [LAMP_PARAM, { key: "percent", label: "plugin.smart-home.param.brightness", type: "number", defaultValue: 50, keyOnly: true }]),
  action("tuya_white", "plugin.smart-home.action.tuya_white.name", "plugin.smart-home.action.tuya_white.desc", [LAMP_PARAM, { key: "white", label: "plugin.smart-home.param.white", type: "number", defaultValue: 0, keyOnly: true }]),
  action("tuya_colour", "plugin.smart-home.action.tuya_colour.name", "plugin.smart-home.action.tuya_colour.desc", [
    LAMP_PARAM,
    {
      key: "colour", label: "plugin.smart-home.param.colour", type: "select", defaultValue: "red", keyOnly: true,
      options: Object.entries(COLOURS).map(([value, { label }]) => ({ value, label })),
    },
  ]),
  action("tuya_all_off", "plugin.smart-home.action.tuya_all_off.name", "plugin.smart-home.action.tuya_all_off.desc", [], false),
];
const ACTION_IDS = new Set(TUYA_ACTIONS.map((a) => a.id));
export const isTuyaAction = (id: string) => ACTION_IDS.has(id);

export const TUYA_SETTINGS: SchemaField[] = [
  { key: "tuyaOrder", label: "plugin.smart-home.name", type: "password", once: true, managed: true },
  { key: "tuyaLamps", label: "plugin.smart-home.name", type: "textarea", readOnly: true, managed: true },
  { key: "tuyaStatus", label: "plugin.smart-home.name", type: "text", readOnly: true, managed: true },
];

/** A device we know of. Without a key it was only seen on the network. */
interface Known {
  id: string;
  name: string;
  key: string;
  ip: string;
  version: string;
}

/** What the editor sees of it: `value` and `label` also make it an option for tiles. */
export interface ListedLamp {
  value: string;
  label: string;
  ip: string;
  version: string;
  hasKey: boolean;
  state: "online" | "offline" | "wrong_key" | "no_key";
  can: { dim: boolean; white: boolean; colour: boolean };
}

type Order =
  | { do: "search" }
  | { do: "fetch"; accessId: string; accessSecret: string; region: string }
  | { do: "add"; id: string; key: string; name?: string; ip?: string }
  | { do: "rename"; id: string; name: string }
  | { do: "remove"; id: string };

interface Link {
  lamp: Lamp;
  connection?: TuyaConnection;
  opening?: Promise<TuyaConnection>;
  problem?: "offline" | "wrong_key";
  retry?: ReturnType<typeof setTimeout>;
  failures: number;
  /** Where dials are on their way to, by what they turn. A quick turn sends only where it ended up. */
  aims: Map<string, number>;
}

const text = (v: unknown) => (typeof v === "string" ? v.trim() : "");
const keyOf = (ev: KeyActionEvent) => `${ev.deviceId}/${ev.pageId}/${ev.keyId}`;

export class TuyaLamps {
  private ctx!: PluginContext;
  private known = new Map<string, Known>();
  private readonly links = new Map<string, Link>();
  private readonly tiles = new Map<string, KeyActionEvent>();
  private discovery?: TuyaDiscovery;
  private orders: Promise<void> = Promise.resolve();
  private lastOrder = "";
  private listed = "";
  private stopped = false;

  constructor(private readonly driver: TuyaDriver) {}

  start(ctx: PluginContext): void {
    this.ctx = ctx;
    this.known = new Map(readKnown(ctx.getSettings()._tuya).map((k) => [k.id, k]));
    this.takeOldSetting();
    this.list();
    this.connectAll();
    this.settingsChanged(ctx);
  }

  stop(): void {
    this.stopped = true;
    this.discovery?.close();
    this.discovery = undefined;
    for (const id of [...this.links.keys()]) this.drop(id);
  }

  settingsChanged(ctx: PluginContext): void {
    const raw = text(ctx.getSettings().tuyaOrder);
    if (!raw) return;
    // Taken. It may hold a key or the access data of an account, so it does not stay in the settings.
    ctx.saveSettings({ tuyaOrder: "" });
    if (raw === this.lastOrder) return; // Its own echo.
    this.lastOrder = raw;
    let order: Order;
    try {
      order = JSON.parse(raw) as Order;
    } catch {
      return;
    }
    this.orders = this.orders.then(() => this.run(order)).catch((e) => this.warn("an order from the editor", e));
  }

  appear(ev: KeyActionEvent): void {
    this.tiles.set(keyOf(ev), ev);
    this.show(ev);
  }

  disappear(ev: KeyActionEvent): void {
    this.tiles.delete(keyOf(ev));
  }

  // ---- Keys and dials ----------------------------------------------------------------------------------------------

  async press(ev: KeyActionEvent): Promise<void> {
    if (ev.actionId === "tuya_all_off") {
      // Lamps only: a socket may feed a fridge.
      const keyed = [...this.known.values()].filter((k) => k.key);
      await Promise.all(keyed.map((k) => this.command(k.id, (lamp) => (lamp.state?.percent === undefined ? null : lamp.power(false)))));
      return this.showAll();
    }
    const id = text(ev.params.deviceId);
    const number = (key: string, or: number) => (Number.isFinite(Number(ev.params[key] ?? or)) ? Number(ev.params[key] ?? or) : or);
    await this.command(id, (lamp) => {
      switch (ev.actionId) {
        case "tuya_brightness":
          return lamp.brightness(number("percent", 50));
        case "tuya_white":
          return lamp.white(number("white", 0));
        case "tuya_colour":
          return lamp.colour(COLOURS[text(ev.params.colour)]?.hue ?? 0);
        default:
          return lamp.power(!lamp.state?.on);
      }
    });
    this.showLamp(id);
  }

  async turn(ev: EncoderActionEvent): Promise<void> {
    const id = text(ev.params.deviceId);
    if (ev.actionId === "tuya_all_off" || !this.known.get(id)?.key) return this.show(ev);
    const link = this.linkOf(id);
    const what = ev.actionId;
    const aim = (from: number) => {
      const next = what === "tuya_colour" ? (from + ev.delta * 10 + 3600) % 360 : Math.max(0, Math.min(100, from + ev.delta * 5));
      link.aims.set(what, next);
    };
    const pending = link.aims.get(what);
    if (pending !== undefined) return aim(pending); // The turn before this one sends it.
    try {
      await this.open(id);
    } catch {
      return this.showLamp(id);
    }
    const state = link.lamp.state;
    if (!state) return;
    if (link.aims.has(what)) return aim(link.aims.get(what)!);
    aim(what === "tuya_colour" ? (state.colour?.hue ?? 0) : what === "tuya_white" ? (state.white ?? 0) : state.on ? (state.percent ?? 0) : 0);
    try {
      for (let sent: number | undefined; sent !== link.aims.get(what); ) {
        sent = link.aims.get(what)!;
        const value = sent;
        const done = await this.command(id, (lamp) =>
          what === "tuya_colour" ? lamp.colour(value) : what === "tuya_white" ? lamp.white(value) : value === 0 ? lamp.power(false) : lamp.brightness(value),
        );
        this.showLamp(id);
        if (!done) break;
      }
    } finally {
      link.aims.delete(what);
    }
  }

  /** False: the lamp did not take it, or cannot do it. */
  private async command(id: string, make: (lamp: Lamp) => Dps | null): Promise<boolean> {
    if (!this.known.get(id)?.key) return false;
    // An open connection may have died unnoticed: then a new one gets the command.
    for (let retry = this.links.get(id)?.connection !== undefined; ; retry = false) {
      let connection: TuyaConnection;
      try {
        connection = await this.open(id);
      } catch {
        return false; // open() has told.
      }
      const link = this.linkOf(id);
      const dps = make(link.lamp);
      if (!dps) return false;
      try {
        await connection.set(dps);
        link.lamp.report(dps);
        return true;
      } catch (e) {
        if (link.connection === connection) link.connection = undefined;
        connection.close();
        if (retry) continue;
        this.warn("switching", e);
        link.problem = problemOf(e);
        this.lost(id);
        return false;
      }
    }
  }

  // ---- Connections -------------------------------------------------------------------------------------------------

  private linkOf(id: string): Link {
    let link = this.links.get(id);
    if (!link) this.links.set(id, (link = { lamp: new Lamp(), failures: 0, aims: new Map() }));
    return link;
  }

  /** Lamps stay connected, so that tiles follow the phone app and a press is quick. Without lamps nothing listens. */
  private connectAll(): void {
    const keyed = [...this.known.values()].filter((k) => k.key);
    if (keyed.length > 0) this.listen();
    for (const k of keyed) void this.open(k.id).catch(() => undefined);
  }

  private open(id: string): Promise<TuyaConnection> {
    const link = this.linkOf(id);
    if (link.connection) return Promise.resolve(link.connection);
    link.opening ??= this.connect(id, link)
      .then((c) => {
        link.connection = c;
        link.problem = undefined;
        link.failures = 0;
        this.changed(id);
        return c;
      })
      .catch((e) => {
        if (this.links.get(id) === link) {
          link.problem = problemOf(e);
          if (link.failures === 0) this.warn("connecting", e);
          this.lost(id);
        }
        throw e;
      })
      .finally(() => (link.opening = undefined));
    return link.opening;
  }

  private async connect(id: string, link: Link): Promise<TuyaConnection> {
    clearTimeout(link.retry);
    const k = this.known.get(id);
    if (!k?.key || !k.ip) throw new TuyaError("unreachable", "no address yet");
    // Unknown until the lamp has announced itself: then each is tried.
    const versions: readonly TuyaVersion[] = isTuyaVersion(k.version) ? [k.version] : TUYA_VERSIONS;
    let failure: unknown;
    for (const version of versions) {
      let connection: TuyaConnection | undefined;
      try {
        connection = await this.driver.open({ id, ip: k.ip, localKey: k.key, version }, {
          onDps: (dps) => {
            link.lamp.report(dps);
            this.changed(id);
          },
          onClose: () => {
            if (link.connection !== connection) return;
            link.connection = undefined;
            link.problem = "offline";
            this.lost(id);
          },
        });
        link.lamp.report(await connection.query());
        if (this.stopped || this.known.get(id) !== k) throw new TuyaError("unreachable", "no longer wanted");
        if (k.version !== version) {
          k.version = version;
          this.save();
        }
        return connection;
      } catch (e) {
        connection?.close();
        failure = e;
        if (e instanceof TuyaError && e.problem === "unreachable") break; // Another version does not help.
      }
    }
    throw failure;
  }

  private lost(id: string): void {
    this.changed(id);
    const link = this.links.get(id);
    if (!link || this.stopped) return;
    clearTimeout(link.retry);
    link.retry = setTimeout(() => void this.open(id).catch(() => undefined), this.driver.retryMs * Math.min(12, 2 ** link.failures++));
    link.retry.unref?.();
  }

  private drop(id: string): void {
    const link = this.links.get(id);
    if (!link) return;
    this.links.delete(id);
    clearTimeout(link.retry);
    const { connection } = link;
    link.connection = undefined;
    connection?.close();
  }

  // ---- Finding -----------------------------------------------------------------------------------------------------

  private listen(): void {
    this.discovery ??= this.driver.discover((a) => this.found(a), (code) => this.ctx.log("warn", `Tuya, listening for lamps: ${code}`));
  }

  private found({ id, ip, version }: Announcement): void {
    const k = this.known.get(id);
    if (k && k.ip === ip && (k.version === version || !isTuyaVersion(version))) return;
    const next: Known = { id, name: k?.name ?? "", key: k?.key ?? "", ip, version: isTuyaVersion(version) ? version : (k?.version || version) };
    this.known.set(id, next);
    this.drop(id); // Its address or version changed.
    this.save();
    if (next.key) this.connectAll();
  }

  private async search(enough: () => boolean = () => false): Promise<void> {
    this.listen();
    this.say("plugin.smart-home.lamps.searching");
    const until = Date.now() + this.driver.searchMs;
    do {
      this.discovery?.call();
      await new Promise((r) => setTimeout(r, Math.min(3000, Math.max(1, until - Date.now()))));
    } while (Date.now() < until && !this.stopped && !enough());
    const seen = [...this.known.values()].filter((k) => k.ip).length;
    this.say(seen ? "plugin.smart-home.lamps.found" : "plugin.smart-home.lamps.found_none", { n: seen });
  }

  // ---- Orders from the wizard --------------------------------------------------------------------------------------

  private async run(order: Order): Promise<void> {
    if (order.do === "search") return this.search();
    if (order.do === "fetch") return this.fetchKeys(order);
    const id = text(order.id);
    if (!id) return;
    if (order.do === "remove") {
      this.known.delete(id);
      this.drop(id);
      this.save();
      return this.say("plugin.smart-home.lamps.removed");
    }
    const k = this.known.get(id);
    if (order.do === "rename") {
      if (!k) return;
      k.name = text(order.name);
      return this.save();
    }
    const key = text(order.key);
    if (Buffer.byteLength(key) !== 16) return this.say("plugin.smart-home.lamps.bad_key");
    await this.learn([{ id, name: text(order.name) || k?.name || "", localKey: key }], text(order.ip));
  }

  private async fetchKeys(order: Extract<Order, { do: "fetch" }>): Promise<void> {
    const region = (order.region in TUYA_REGIONS ? order.region : "eu") as TuyaRegion;
    this.say("plugin.smart-home.lamps.fetching");
    let devices: CloudDevice[];
    try {
      devices = await this.driver.fetchKeys({ accessId: text(order.accessId), accessSecret: text(order.accessSecret), region });
    } catch (e) {
      this.warn("getting the keys", e);
      return this.say(CLOUD_TEXTS[e instanceof TuyaCloudError ? e.problem : "offline"]);
    }
    if (devices.length === 0) return this.say("plugin.smart-home.lamps.cloud_empty");
    await this.learn(devices);
  }

  /** Takes keys, finds the lamps that have no address yet, and tries them all. */
  private async learn(devices: CloudDevice[], ip = ""): Promise<void> {
    for (const d of devices) {
      const k = this.known.get(d.id);
      this.drop(d.id);
      this.known.set(d.id, { id: d.id, name: d.name || k?.name || "", key: d.localKey, ip: ip || k?.ip || "", version: k?.version ?? "" });
    }
    this.save();
    const located = () => devices.every((d) => this.known.get(d.id)?.ip);
    if (!located()) await this.search(located);
    const answers = await Promise.all(devices.map((d) => this.open(d.id).then(() => true, () => false)));
    this.list();
    const n = answers.filter(Boolean).length;
    this.say(n === devices.length ? "plugin.smart-home.lamps.ready" : "plugin.smart-home.lamps.ready_some", { n, all: devices.length });
  }

  private say(what: TextKey, params: Record<string, string | number> = {}): void {
    this.ctx.saveSettings({ tuyaStatus: this.ctx.t(what, params) });
  }

  // ---- Settings and tiles ------------------------------------------------------------------------------------------

  /** Up to version 0.5 lamps were typed in as JSON in a field of the editor, keys included. */
  private takeOldSetting(): void {
    const old = text(this.ctx.getSettings().tuyaDevicesJson);
    if (!old) return;
    for (const k of readKnown(old)) if (!this.known.has(k.id)) this.known.set(k.id, k);
    this.ctx.saveSettings({ tuyaDevicesJson: "" });
    this.save();
  }

  private save(): void {
    this.ctx.saveSettings({ _tuya: JSON.stringify([...this.known.values()]) });
    this.list();
  }

  private list(): void {
    const lamps = [...this.known.values()].map((k): ListedLamp => {
      const link = this.links.get(k.id);
      const state = link?.lamp.state;
      return {
        value: k.id,
        label: k.name || `Tuya …${k.id.slice(-4)}`,
        ip: k.ip,
        version: k.version,
        hasKey: k.key !== "",
        state: !k.key ? "no_key" : link?.connection ? "online" : link?.problem === "wrong_key" ? "wrong_key" : "offline",
        can: { dim: state?.percent !== undefined, white: state?.white !== undefined, colour: state?.colour !== undefined },
      };
    });
    const next = JSON.stringify(lamps);
    if (next === this.listed) return;
    this.listed = next;
    this.ctx.saveSettings({ tuyaLamps: next });
  }

  private changed(id: string): void {
    if (this.stopped) return;
    this.list();
    this.showLamp(id);
  }

  private showLamp(id: string): void {
    for (const ev of this.tiles.values()) if (ev.actionId === "tuya_all_off" || text(ev.params.deviceId) === id) this.show(ev);
  }

  private showAll(): void {
    for (const ev of this.tiles.values()) this.show(ev);
  }

  private show(ev: KeyActionEvent): void {
    const t = this.ctx.t;
    const target = { deviceId: ev.deviceId, pageId: ev.pageId, keyId: ev.keyId };
    if (ev.actionId === "tuya_all_off") {
      const n = [...this.links.values()].filter((l) => l.connection && l.lamp.state?.on && l.lamp.state.percent !== undefined).length;
      return this.ctx.setTile({ ...target, valueText: n ? t("plugin.smart-home.tile.lamps_on", { n }) : t("plugin.smart-home.tile.off"), toggleState: n > 0 });
    }
    const link = this.links.get(text(ev.params.deviceId));
    const state = link?.lamp.state;
    if (!link?.connection || !state) {
      // Not yet asked is no failure: the first answer fills the tile.
      if (!link?.problem) return;
      const own = OWN_COLOUR.some((key) => ev.params[key] !== undefined);
      this.ctx.setTile({ ...target, valueText: t("plugin.smart-home.tile.no_answer"), toggleState: false, ...(own ? {} : { bgColor: 0, progress: 0 }) });
      return;
    }
    const set = isSet(ev, state);
    if (set !== undefined) return this.ctx.setTile({ ...target, toggleState: set, valueText: "" });
    this.ctx.setTile({
      ...target,
      toggleState: state.on,
      valueText: valueOf(ev.actionId, state, t),
      bgColor: tileColour(state),
      ...(state.percent === undefined ? {} : { progress: progressOf(ev.actionId, state) }),
    });
  }

  private warn(what: string, e: unknown): void {
    // Only our own errors: others might quote a request.
    this.ctx.log("warn", `Tuya, ${what}: ${e instanceof TuyaError || e instanceof TuyaCloudError ? e.message : "failed"}`);
  }
}

/** Parameters that make a tile a key for one setting ("Warm"). It keeps its own look; without them the tile shows the lamp. */
const OWN_COLOUR = ["percent", "white", "colour"];

/** Whether the lamp is at what this key sets; undefined for a tile that shows the lamp. */
function isSet(ev: KeyActionEvent, state: LampState): boolean | undefined {
  const { percent, white, colour } = ev.params;
  if (ev.actionId === "tuya_brightness" && percent !== undefined) return state.on && Math.abs((state.percent ?? 0) - Number(percent)) <= 1;
  if (ev.actionId === "tuya_white" && white !== undefined) return state.on && !state.coloured && Math.abs((state.white ?? 0) - Number(white)) <= 2;
  if (ev.actionId === "tuya_colour" && colour !== undefined) return state.on && state.coloured && Math.abs((state.colour?.hue ?? 0) - (COLOURS[text(colour)]?.hue ?? 0)) <= 2;
  return undefined;
}

function valueOf(action: string, state: LampState, t: PluginContext["t"]): string {
  if (!state.on) return t("plugin.smart-home.tile.off");
  if (action === "tuya_white" && state.white !== undefined && !state.coloured) {
    return t(state.white < 34 ? "plugin.smart-home.tile.warm" : state.white < 67 ? "plugin.smart-home.tile.neutral" : "plugin.smart-home.tile.cold");
  }
  return state.percent === undefined ? t("plugin.smart-home.tile.on") : `${state.percent}%`;
}

function progressOf(action: string, state: LampState): number {
  if (!state.on) return 0;
  if (action === "tuya_white" && !state.coloured) return (state.white ?? 0) / 100;
  if (action === "tuya_colour" && state.coloured) return (state.colour?.hue ?? 0) / 360;
  return (state.percent ?? 100) / 100;
}

const problemOf = (e: unknown) => (e instanceof TuyaError && e.problem === "wrong_key" ? "wrong_key" : "offline");

/** Reads `_tuya` and the old `tuyaDevicesJson` (`localKey`, no name). */
function readKnown(raw: unknown): Known[] {
  try {
    const list = JSON.parse(text(raw) || "[]") as unknown;
    if (!Array.isArray(list)) return [];
    return list.flatMap((item: Record<string, unknown> | null) => {
      const id = text(item?.id);
      if (!item || !id) return [];
      const key = text(item.key) || text(item.localKey);
      return [{ id, name: text(item.name), key: Buffer.byteLength(key) === 16 ? key : "", ip: text(item.ip), version: text(item.version) }];
    });
  } catch {
    return [];
  }
}
