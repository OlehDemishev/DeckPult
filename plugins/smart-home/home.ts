// Lamps as the user sees them: one kind of tile, whatever a lamp is connected through. The sources (`tuya.ts`, `matter.ts`,
// `home-assistant.ts`) know how to reach a lamp; tiles, dials, "the lamp used last" and the list for the editor are here.
import type { EncoderActionEvent, KeyActionEvent, PluginActionDef, PluginContext, SchemaField } from "../../plugin-host/src/sdk.js";
import type { TextKey } from "../../plugin-host/src/text.js";
import { tileColour, whiteColour, type LampState } from "./lamp.js";

export type LightStatus = "online" | "offline" | "wrong_key" | "no_key";

export interface Light {
  id: string;
  name: string;
  status: LightStatus;
  /** Still on its first try: nothing is known, which is no failure. */
  asking?: boolean;
  /** False for a socket or switch, which may feed a fridge: "all lamps off" leaves it alone. */
  lamp: boolean;
  /** What it said last; null before it said anything. */
  now: LampState | null;
  /** Tuya: for the lamp wizard. */
  ip?: string;
  version?: string;
}

/** Exactly one of them. Everything but `on: false` and `timer: 0` also switches the lamp on. `timer`: seconds until off. */
export type LightChange = { on: boolean } | { percent: number } | { white: number } | { hue: number } | { timer: number };

export interface LightSource {
  readonly source: "tuya" | "matter" | "ha";
  owns(id: string): boolean;
  lights(): Light[];
  /** Connects if needed. Null: the lamp cannot be reached. */
  ready(id: string): Promise<LampState | null>;
  /** False: the lamp did not take it, or cannot do it. */
  apply(id: string, change: LightChange): Promise<boolean>;
  /** A source without it gets names from here. */
  rename?(id: string, name: string): void;
  remove?(id: string): void;
}

/** What the editor sees: `value` and `label` also make it an option for tiles. */
export interface ListedLight {
  value: string;
  label: string;
  source: LightSource["source"];
  state: LightStatus;
  can: { dim: boolean; white: boolean; colour: boolean; timer: boolean };
  ip?: string;
  version?: string;
}

/** Stands for the lamp that was pressed or turned last on the same deck. */
export const LAST = "last";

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

const LAMP_PARAM: SchemaField = {
  key: "deviceId", label: "plugin.smart-home.param.lamp", type: "select", required: true, optionsFrom: "lights",
  options: [{ value: LAST, label: "plugin.smart-home.param.last" }],
};
const action = (id: string, name: TextKey, description: TextKey, params: SchemaField[], supportsEncoder = true): PluginActionDef => ({
  id, name, description, isWidget: true, supportsEncoder, params,
});

export const HOME_ACTIONS: PluginActionDef[] = [
  action("lamp_open", "plugin.smart-home.action.lamp_open.name", "plugin.smart-home.action.lamp_open.desc", [{ ...LAMP_PARAM, options: [] }], false),
  action("lamp_toggle", "plugin.smart-home.action.lamp_toggle.name", "plugin.smart-home.action.lamp_toggle.desc", [LAMP_PARAM]),
  action("lamp_brightness", "plugin.smart-home.action.lamp_brightness.name", "plugin.smart-home.action.lamp_brightness.desc", [LAMP_PARAM, { key: "percent", label: "plugin.smart-home.param.brightness", type: "number", defaultValue: 50, keyOnly: true }]),
  action("lamp_white", "plugin.smart-home.action.lamp_white.name", "plugin.smart-home.action.lamp_white.desc", [LAMP_PARAM, { key: "white", label: "plugin.smart-home.param.white", type: "number", defaultValue: 0, keyOnly: true }]),
  action("lamp_colour", "plugin.smart-home.action.lamp_colour.name", "plugin.smart-home.action.lamp_colour.desc", [
    LAMP_PARAM,
    {
      key: "colour", label: "plugin.smart-home.param.colour", type: "select", defaultValue: "red", keyOnly: true,
      options: Object.entries(COLOURS).map(([value, { label }]) => ({ value, label })),
    },
  ]),
  action("lamp_timer", "plugin.smart-home.action.lamp_timer.name", "plugin.smart-home.action.lamp_timer.desc", [LAMP_PARAM]),
  action("lamps_off", "plugin.smart-home.action.lamps_off.name", "plugin.smart-home.action.lamps_off.desc", [], false),
  action("lamps_page", "plugin.smart-home.action.lamps_page.name", "plugin.smart-home.action.lamps_page.desc", [], false),
];

export const HOME_SETTINGS: SchemaField[] = [
  { key: "homeOrder", label: "plugin.smart-home.name", type: "text", once: true, managed: true },
  { key: "lights", label: "plugin.smart-home.name", type: "textarea", readOnly: true, managed: true },
];

/** Tiles made before lamps had one action for every source. */
const OLD_ACTIONS: Record<string, string> = {
  tuya_toggle: "lamp_toggle", tuya_brightness: "lamp_brightness", tuya_white: "lamp_white", tuya_colour: "lamp_colour", tuya_all_off: "lamps_off",
};
const ACTION_IDS = new Set(HOME_ACTIONS.map((a) => a.id));
/** The event as one of `HOME_ACTIONS`, or undefined for another action of the plugin. */
export function homeEvent<E extends KeyActionEvent>(ev: E): E | undefined {
  const actionId = OLD_ACTIONS[ev.actionId] ?? ev.actionId;
  return ACTION_IDS.has(actionId) ? { ...ev, actionId } : undefined;
}

const text = (v: unknown) => (typeof v === "string" ? v.trim() : "");
const keyOf = (ev: KeyActionEvent) => `${ev.deviceId}/${ev.pageId}/${ev.keyId}`;
const isTotal = (actionId: string) => actionId === "lamps_off" || actionId === "lamps_page";

export class Home {
  private ctx!: PluginContext;
  private readonly tiles = new Map<string, KeyActionEvent>();
  /** By deck: the lamp used last. */
  private readonly last = new Map<string, string>();
  /** Where dials are on their way to, by lamp and what they turn. A quick turn sends only where it ended up. */
  private readonly aims = new Map<string, number>();
  /** Tiles held down long: letting go does nothing more. */
  private readonly held = new Set<string>();
  private clock?: ReturnType<typeof setInterval>;
  private names: Record<string, string> = {};
  private listed = "";
  private lastOrder = "";
  private stopped = false;

  constructor(private readonly sources: LightSource[]) {}

  start(ctx: PluginContext): void {
    this.ctx = ctx;
    try {
      this.names = JSON.parse(text(ctx.getSettings()._names) || "{}") as Record<string, string>;
    } catch {
      this.names = {};
    }
    this.changed();
    this.clock = setInterval(() => this.countDown(), 15_000);
    this.clock.unref?.();
    this.settingsChanged(ctx);
  }

  stop(): void {
    this.stopped = true;
    clearInterval(this.clock);
  }

  settingsChanged(ctx: PluginContext): void {
    const raw = text(ctx.getSettings().homeOrder);
    if (!raw) return;
    ctx.saveSettings({ homeOrder: "" });
    if (raw === this.lastOrder) return; // Its own echo.
    this.lastOrder = raw;
    let order: { do?: string; id?: unknown; name?: unknown };
    try {
      order = JSON.parse(raw) as typeof order;
    } catch {
      return;
    }
    const id = text(order.id);
    const source = this.sourceOf(id);
    if (!source) return;
    if (order.do === "remove") {
      delete this.names[id];
      ctx.saveSettings({ _names: JSON.stringify(this.names) });
      source.remove?.(id);
    } else if (order.do === "rename" && source.rename) source.rename(id, text(order.name));
    else if (order.do === "rename") {
      if (text(order.name)) this.names[id] = text(order.name);
      else delete this.names[id];
      ctx.saveSettings({ _names: JSON.stringify(this.names) });
      this.changed(id);
    }
  }

  appear(ev: KeyActionEvent): void {
    this.tiles.set(keyOf(ev), ev);
    this.show(ev, this.all());
  }

  disappear(ev: KeyActionEvent): void {
    this.tiles.delete(keyOf(ev));
  }

  /** A source has news of one lamp, or of its list. */
  changed(id?: string): void {
    if (this.stopped || !this.ctx) return;
    const all = this.all();
    this.list(all);
    for (const ev of this.tiles.values()) {
      const wanted = text(ev.params.deviceId);
      if (!id || isTotal(ev.actionId) || wanted === id || wanted === LAST) this.show(ev, all);
    }
  }

  // ---- Keys and dials ----------------------------------------------------------------------------------------------

  async press(ev: KeyActionEvent): Promise<void> {
    if (ev.actionId === "lamps_page") return; // The tile is a folder: the deck opens the page.
    if (ev.actionId === "lamp_open") return void this.held.delete(keyOf(ev)); // Letting go opens, holding switches.
    if (ev.actionId === "lamps_off") {
      await Promise.all(this.all().filter((l) => l.status !== "no_key").map(async ({ id }) => {
        const source = this.sourceOf(id)!;
        await source.ready(id);
        if (source.lights().find((l) => l.id === id)?.lamp) await source.apply(id, { on: false });
      }));
      return this.changed();
    }
    const id = this.target(ev);
    const source = this.sourceOf(id);
    if (!source) return;
    const number = (key: string, or: number) => (Number.isFinite(Number(ev.params[key] ?? or)) ? Number(ev.params[key] ?? or) : or);
    const now = await source.ready(id);
    if (now) {
      const change: LightChange =
        ev.actionId === "lamp_brightness" ? { percent: number("percent", 50) }
        : ev.actionId === "lamp_white" ? { white: number("white", 0) }
        : ev.actionId === "lamp_colour" ? { hue: COLOURS[text(ev.params.colour)]?.hue ?? 0 }
        : ev.actionId === "lamp_timer" ? { timer: now.timer ? 0 : 30 * 60 }
        : { on: !now.on };
      await source.apply(id, change);
    }
    this.changed(id);
  }

  /** Held down: a device's tile switches it without opening it. */
  async hold(ev: KeyActionEvent): Promise<void> {
    if (ev.actionId !== "lamp_open") return;
    this.held.add(keyOf(ev));
    await this.press({ ...ev, actionId: "lamp_toggle" });
  }

  /** Let go: a device's tile opens the device's own page. A deck without one gets a switch. */
  async release(ev: KeyActionEvent): Promise<void> {
    if (ev.actionId !== "lamp_open" || this.held.delete(keyOf(ev))) return;
    const id = text(ev.params.deviceId);
    const page = id ? this.pageOf(ev, id) : undefined;
    if (page) this.ctx.switchPage(ev.deviceId, page);
    else await this.press({ ...ev, actionId: "lamp_toggle" });
  }

  /** Found by its tiles, so it may be renamed, moved or changed freely: the other page with most tiles for this device. */
  private pageOf(ev: KeyActionEvent, id: string): string | undefined {
    const count = new Map<string, number>();
    for (const t of this.tiles.values()) {
      if (t.deviceId !== ev.deviceId || t.pageId === ev.pageId || t.actionId === "lamp_open" || text(t.params.deviceId) !== id) continue;
      count.set(t.pageId, (count.get(t.pageId) ?? 0) + 1);
    }
    return [...count].reduce<[string, number] | undefined>((best, c) => (best && best[1] >= c[1] ? best : c), undefined)?.[0];
  }

  async turn(ev: EncoderActionEvent): Promise<void> {
    if (isTotal(ev.actionId)) return;
    const id = this.target(ev);
    const source = this.sourceOf(id);
    if (!source) return;
    const what = ev.actionId;
    const key = `${what}/${id}`;
    const aim = (from: number) =>
      this.aims.set(key, what === "lamp_colour" ? Math.max(0, Math.min(HUE_END, from + ev.delta * 18)) : Math.max(0, Math.min(100, from + ev.delta * 5)));
    const pending = () => this.aims.get(key);
    if (pending() !== undefined) return void aim(pending()!); // The turn before this one sends it.
    const now = await source.ready(id);
    if (!now) return this.changed(id);
    if (pending() !== undefined) return void aim(pending()!);
    if (what === "lamp_timer" ? now.timer === undefined : now.percent === undefined) return;
    if ((what === "lamp_white" && now.white === undefined) || (what === "lamp_colour" && !now.colour)) return;
    // From where the tile's bar is, so that the bar the finger moves is right.
    aim(Math.round(progressOf(what, now) * (what === "lamp_colour" ? 360 : 100)));
    try {
      for (let sent: number | undefined; sent !== pending(); ) {
        sent = pending()!;
        const done = await source.apply(id, what === "lamp_colour" ? { hue: sent } : what === "lamp_white" ? { white: sent } : what === "lamp_timer" ? { timer: sent * 60 } : sent === 0 ? { on: false } : { percent: sent });
        this.changed(id);
        if (!done) break;
      }
    } finally {
      this.aims.delete(key);
    }
  }

  /** The lamp an event is about. One that is named becomes the one used last. */
  private target(ev: KeyActionEvent): string {
    const id = text(ev.params.deviceId);
    if (id === LAST) return this.lastOn(ev.deviceId, this.all());
    if (id && this.last.get(ev.deviceId) !== id) {
      this.last.set(ev.deviceId, id);
      this.changed();
    }
    return id;
  }

  private lastOn(deck: string, all: Light[]): string {
    const id = this.last.get(deck);
    if (id && all.some((l) => l.id === id)) return id;
    const usable = all.filter((l) => l.status !== "no_key");
    return (usable.find((l) => l.lamp && l.status === "online") ?? usable[0])?.id ?? "";
  }

  private sourceOf(id: string): LightSource | undefined {
    return id ? this.sources.find((s) => s.owns(id)) : undefined;
  }

  private all(): Light[] {
    return this.sources.flatMap((s) => s.lights()).map((l) => (this.names[l.id] ? { ...l, name: this.names[l.id]! } : l));
  }

  // ---- What is shown -----------------------------------------------------------------------------------------------

  private list(all: Light[]): void {
    const next = JSON.stringify(all.map((l): ListedLight => ({
      value: l.id,
      label: l.name,
      source: this.sourceOf(l.id)!.source,
      state: l.status,
      can: { dim: l.now?.percent !== undefined, white: l.now?.white !== undefined, colour: l.now?.colour !== undefined, timer: l.now?.timer !== undefined },
      ...(l.ip === undefined ? {} : { ip: l.ip, version: l.version }),
    })));
    if (next === this.listed) return;
    this.listed = next;
    this.ctx.saveSettings({ lights: next });
  }

  /** What is left of timers. */
  private countDown(): void {
    const all = this.all();
    if (!all.some((l) => l.now?.timer)) return;
    for (const ev of this.tiles.values()) if (ev.actionId === "lamp_timer") this.show(ev, all);
  }

  private show(ev: KeyActionEvent, all: Light[]): void {
    const t = this.ctx.t;
    const target = { deviceId: ev.deviceId, pageId: ev.pageId, keyId: ev.keyId };
    if (isTotal(ev.actionId)) {
      const n = all.filter((l) => l.lamp && l.status === "online" && l.now?.on).length;
      return this.ctx.setTile({ ...target, valueText: n ? t("plugin.smart-home.tile.lamps_on", { n }) : t("plugin.smart-home.tile.off"), toggleState: n > 0 });
    }
    const follows = text(ev.params.deviceId) === LAST;
    const id = follows ? this.lastOn(ev.deviceId, all) : text(ev.params.deviceId);
    const light = all.find((l) => l.id === id);
    if (!light) return;
    const own = hasOwnLook(ev);
    // A device's tile has its name, also after a rename; one for the lamp used last says which one that is.
    const label = ev.actionId === "lamp_open" || ev.params.showName === true || (follows && !own) ? { label: light.name } : {};
    if (light.status !== "online" || !light.now) {
      if (light.asking) return;
      return this.ctx.setTile({ ...target, ...label, valueText: own ? "" : t("plugin.smart-home.tile.no_answer"), toggleState: false, ...(own ? {} : { bgColor: 0, progress: 0 }) });
    }
    const state = light.now;
    if (own) return this.ctx.setTile({ ...target, toggleState: isSet(ev, state), valueText: "" });
    if (ev.actionId === "lamp_timer") {
      const minutes = Math.ceil((state.timer ?? 0) / 60);
      if (ev.params.compact === true) {
        const left = `${Math.floor(minutes / 60)}:${String(minutes % 60).padStart(2, "0")}`;
        return this.ctx.setTile({ ...target, valueText: minutes ? left : t("plugin.smart-home.tile.timer"), toggleState: minutes > 0, progress: progressOf(ev.actionId, state) });
      }
      return this.ctx.setTile({ ...target, ...label, toggleState: minutes > 0, valueText: t("plugin.smart-home.tile.minutes", { n: minutes }), progress: progressOf(ev.actionId, state) });
    }
    if (ev.actionId === "lamp_open" || ev.params.showName === true) {
      return this.ctx.setTile({ ...target, ...label, toggleState: state.on, valueText: t(state.on ? "plugin.smart-home.tile.on" : "plugin.smart-home.tile.off"), bgColor: tileColour(state) });
    }
    this.ctx.setTile({
      ...target,
      ...label,
      toggleState: state.on,
      valueText: ev.params.compact === true && ev.actionId === "lamp_white" ? whiteName(state, t) : valueOf(ev.actionId, state, t),
      // The tile for white looks like the white it gives, also while the lamp shows a colour.
      bgColor: ev.actionId === "lamp_white" && state.on && state.white !== undefined ? whiteColour(state.white) : tileColour(state),
      ...(state.percent === undefined ? {} : { progress: progressOf(ev.actionId, state) }),
    });
  }
}

/** `compact: true` is for a bar on a low tile, where the deck has room for the value but not for the label: it says what it is. */
function whiteName(state: LampState, t: PluginContext["t"]): string {
  const white = state.on && !state.coloured ? (state.white ?? 50) : 50;
  return t(white < 34 ? "plugin.smart-home.tile.warm_white" : white < 67 ? "plugin.smart-home.tile.white" : "plugin.smart-home.tile.cold_white");
}

/** Parameters that make a tile a key for one setting ("Warm"). It keeps its own look; without them the tile shows the lamp. */
const OWN_LOOK = ["percent", "white", "colour"];
const hasOwnLook = (ev: KeyActionEvent) => OWN_LOOK.some((key) => ev.params[key] !== undefined);

/** Whether the lamp is at what this key sets. Lamps round what they are told, so nearly counts. */
function isSet(ev: KeyActionEvent, state: LampState): boolean {
  if (!state.on) return false;
  const { percent, white, colour } = ev.params;
  if (ev.actionId === "lamp_brightness") return Math.abs((state.percent ?? 0) - Number(percent)) <= 1;
  if (ev.actionId === "lamp_white") return !state.coloured && Math.abs((state.white ?? 0) - Number(white)) <= 2;
  return state.coloured && apart(state.colour?.hue ?? 0, COLOURS[text(colour)]?.hue ?? 0) <= 4;
}

/** The end of the colour bar. 360 would be red again, and the bar would jump to its start. */
const HUE_END = 359;

/** Between two hues, around the circle. */
const apart = (a: number, b: number) => Math.min(Math.abs(a - b), 360 - Math.abs(a - b));

function valueOf(action: string, state: LampState, t: PluginContext["t"]): string {
  if (!state.on) return t("plugin.smart-home.tile.off");
  if (action === "lamp_white" || action === "lamp_colour") {
    if (state.coloured && state.colour) {
      if (action === "lamp_white") return t("plugin.smart-home.tile.white"); // Two dials of one lamp differ.
      const { hue } = state.colour;
      return t(Object.values(COLOURS).reduce((best, c) => (apart(c.hue, hue) < apart(best.hue, hue) ? c : best)).label);
    }
    if (action === "lamp_colour") return t("plugin.smart-home.param.colour");
    if (state.white !== undefined) {
      return t(state.white < 34 ? "plugin.smart-home.tile.warm" : state.white < 67 ? "plugin.smart-home.tile.neutral" : "plugin.smart-home.tile.cold");
    }
  }
  return state.percent === undefined ? t("plugin.smart-home.tile.on") : `${state.percent}%`;
}

function progressOf(action: string, state: LampState): number {
  if (!state.on) return 0;
  if (action === "lamp_timer") return Math.min(1, Math.ceil((state.timer ?? 0) / 60) / 100); // The whole bar: 100 minutes.
  if (action === "lamp_white") return state.coloured ? 0 : (state.white ?? 0) / 100;
  if (action === "lamp_colour") return state.coloured ? (state.colour?.hue ?? 0) / 360 : 0;
  return (state.percent ?? 100) / 100;
}
