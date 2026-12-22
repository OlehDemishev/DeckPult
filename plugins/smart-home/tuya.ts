// Lamps and sockets with Tuya inside (LSC and others) in the smart-home plugin: over the local network only (D-067).
//
// Ids, addresses and keys are in the setting `_tuya`, which stays between this plugin and the app's settings store (the
// Keychain on a Mac). The editor's lamp wizard gives orders in `tuyaOrder` and reads `lights`, which holds no keys.
import type { PluginContext, SchemaField } from "../../plugin-host/src/sdk.js";
import type { TextKey } from "../../plugin-host/src/text.js";
import { fetchTuyaKeys, TUYA_REGIONS, TuyaCloudError, type CloudAccess, type CloudDevice, type CloudProblem, type TuyaRegion } from "./tuya-cloud.js";
import { openTuya, TuyaError, type TuyaConnection, type TuyaHandlers, type TuyaTarget } from "./tuya-connection.js";
import { discoverTuya, type TuyaDiscovery } from "./tuya-discovery.js";
import type { Light, LightChange, LightSource } from "./home.js";
import { Lamp, type LampState } from "./lamp.js";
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

const CLOUD_TEXTS: Record<CloudProblem, TextKey> = {
  wrong_access: "plugin.smart-home.lamps.cloud_wrong_access",
  no_permission: "plugin.smart-home.lamps.cloud_no_permission",
  offline: "plugin.smart-home.lamps.cloud_offline",
  refused: "plugin.smart-home.lamps.cloud_refused",
};

export const TUYA_SETTINGS: SchemaField[] = [
  { key: "tuyaOrder", label: "plugin.smart-home.name", type: "password", once: true, managed: true },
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

type Order =
  | { do: "search" }
  | { do: "fetch"; accessId: string; accessSecret: string; region: string }
  | { do: "add"; id: string; key: string; name?: string; ip?: string };

interface Link {
  lamp: Lamp;
  connection?: TuyaConnection;
  opening?: Promise<TuyaConnection>;
  problem?: "offline" | "wrong_key";
  /** Its data points are in the log. */
  asked?: boolean;
  retry?: ReturnType<typeof setTimeout>;
  failures: number;
}

/** Announcements are not signed, so anyone on the network can send them: lamps without a key are taken only up to here. */
const MAX_KEYLESS = 64;

const text = (v: unknown) => (typeof v === "string" ? v.trim() : "");

export class TuyaLamps implements LightSource {
  readonly source = "tuya";
  private ctx!: PluginContext;
  private known = new Map<string, Known>();
  private readonly links = new Map<string, Link>();
  private discovery?: TuyaDiscovery;
  private orders: Promise<void> = Promise.resolve();
  private lastOrder = "";
  private searching = false;
  private saved = "";
  private stopped = false;

  constructor(private readonly driver: TuyaDriver, private readonly tell: (id?: string) => void) {}

  start(ctx: PluginContext): void {
    this.ctx = ctx;
    this.known = new Map(readKnown(ctx.getSettings()._tuya).map((k) => [k.id, k]));
    this.takeOldSetting();
    this.tell();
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

  // ---- As a source of lamps ----------------------------------------------------------------------------------------

  owns(id: string): boolean {
    return this.known.has(id);
  }

  lights(): Light[] {
    return [...this.known.values()].map((k): Light => {
      const link = this.links.get(k.id);
      const now = link?.lamp.state ?? null;
      return {
        id: k.id,
        name: k.name || `Tuya …${k.id.slice(-4)}`,
        status: !k.key ? "no_key" : link?.connection ? "online" : link?.problem === "wrong_key" ? "wrong_key" : "offline",
        asking: k.key !== "" && !link?.connection && !link?.problem,
        lamp: now?.percent !== undefined,
        now,
        // Told while there is no key, to tell the devices apart.
        ...(k.key ? {} : { ip: k.ip, version: k.version }),
      };
    });
  }

  async ready(id: string): Promise<LampState | null> {
    if (!this.known.get(id)?.key) return null;
    return this.open(id).then(() => this.linkOf(id).lamp.state, () => null);
  }

  apply(id: string, change: LightChange): Promise<boolean> {
    return this.command(id, (lamp) =>
      "on" in change ? lamp.power(change.on) : "percent" in change ? lamp.brightness(change.percent) : "white" in change ? lamp.white(change.white) : "timer" in change ? lamp.timer(change.timer) : lamp.colour(change.hue),
    );
  }

  rename(id: string, name: string): void {
    const k = this.known.get(id);
    if (!k) return;
    k.name = name;
    this.save();
  }

  remove(id: string): void {
    this.known.delete(id);
    this.drop(id);
    this.save();
    this.say("plugin.smart-home.lamps.removed");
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
    if (!link) this.links.set(id, (link = { lamp: new Lamp(), failures: 0 }));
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
        const told = await connection.query();
        link.lamp.report(told);
        // Which ones a lamp has says what it can do. Only the numbers, no values.
        if (!link.asked) this.ctx.log("info", `Tuya: a lamp reports data points ${Object.keys(told).join(", ")}`);
        link.asked = true;
        if (this.stopped || this.known.get(id) !== k) throw new TuyaError("unreachable", "no longer wanted");
        k.version = version;
        this.save(); // The lamp proved with its key that this is its address.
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
    if (!k && (!this.searching || id.length > 64 || [...this.known.values()].filter((x) => !x.key).length >= MAX_KEYLESS)) return;
    if (this.links.get(id)?.connection) return; // It answers where it is; if it moved, that connection ends.
    if (k && k.ip === ip && (k.version === version || !isTuyaVersion(version))) return;
    const next: Known = { id, name: k?.name ?? "", key: k?.key ?? "", ip, version: isTuyaVersion(version) ? version : (k?.version || version) };
    this.known.set(id, next);
    this.drop(id); // Its address or version changed.
    if (next.key) this.connectAll();
    else this.tell();
  }

  private async search(enough: () => boolean = () => false): Promise<void> {
    this.listen();
    this.say("plugin.smart-home.lamps.searching");
    this.searching = true;
    const until = Date.now() + this.driver.searchMs;
    do {
      this.discovery?.call();
      await new Promise((r) => setTimeout(r, Math.min(3000, Math.max(1, until - Date.now()))));
    } while (Date.now() < until && !this.stopped && !enough());
    this.searching = false;
    const seen = [...this.known.values()].filter((k) => k.ip).length;
    this.say(seen ? "plugin.smart-home.lamps.found" : "plugin.smart-home.lamps.found_none", { n: seen });
  }

  // ---- Orders from the wizard --------------------------------------------------------------------------------------

  private async run(order: Order): Promise<void> {
    if (order.do === "search") return this.search();
    if (order.do === "fetch") return this.fetchKeys(order);
    const id = text(order.id);
    if (!id) return;
    const k = this.known.get(id);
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
    const n = answers.filter(Boolean).length;
    this.say(n === devices.length ? "plugin.smart-home.lamps.ready" : "plugin.smart-home.lamps.ready_some", { n, all: devices.length });
  }

  private say(what: TextKey, params: Record<string, string | number> = {}): void {
    this.ctx.saveSettings({ tuyaStatus: this.ctx.t(what, params) });
  }

  // ---- Settings ----------------------------------------------------------------------------------------------------

  /** Up to version 0.5 lamps were typed in as JSON in a field of the editor, keys included. */
  private takeOldSetting(): void {
    const old = text(this.ctx.getSettings().tuyaDevicesJson);
    if (!old) return;
    for (const k of readKnown(old)) if (!this.known.has(k.id)) this.known.set(k.id, k);
    this.ctx.saveSettings({ tuyaDevicesJson: "" });
    this.save();
  }

  private save(): void {
    // Only lamps with a key: the others are found again by a search.
    const next = JSON.stringify([...this.known.values()].filter((k) => k.key));
    if (next !== this.saved) this.ctx.saveSettings({ _tuya: next });
    this.saved = next;
    this.tell();
  }

  private changed(id: string): void {
    if (!this.stopped) this.tell(id);
  }

  private warn(what: string, e: unknown): void {
    // Only our own errors: others might quote a request.
    this.ctx.log("warn", `Tuya, ${what}: ${e instanceof TuyaError || e instanceof TuyaCloudError ? e.message : "failed"}`);
  }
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
