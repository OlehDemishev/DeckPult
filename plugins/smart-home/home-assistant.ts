// Lamps of the user's own Home Assistant, for everything that has no Matter (D-066). They are read together, every few seconds.
import type { PluginContext, SchemaField } from "../../plugin-host/src/sdk.js";
import type { Light, LightChange, LightSource } from "./home.js";
import type { LampState } from "./lamp.js";

export type HaFetch = (baseUrl: string, token: string, path: string, method: "GET" | "POST", body?: unknown) => Promise<unknown>;

export const HA_SETTINGS: SchemaField[] = [
  { key: "haUrl", label: "plugin.smart-home.setting.haUrl.label", type: "text", managed: true, placeholder: "plugin.smart-home.setting.haUrl.placeholder" },
  { key: "haToken", label: "plugin.smart-home.setting.haToken.label", type: "password", managed: true },
  { key: "haStatus", label: "plugin.smart-home.name", type: "text", readOnly: true, managed: true },
];

const POLL_MS = 10_000;
const PREFIX = "ha:";

interface Entity {
  entity_id?: unknown;
  state?: unknown;
  attributes?: Record<string, unknown>;
}

export class HomeAssistantLamps implements LightSource {
  readonly source = "ha";
  private ctx!: PluginContext;
  private found = new Map<string, Light & { kelvin?: [number, number] }>();
  private timer?: ReturnType<typeof setInterval>;
  private account = "";
  private status = "";

  constructor(private readonly fetch: HaFetch, private readonly changed: (id?: string) => void) {}

  start(ctx: PluginContext): void {
    this.ctx = ctx;
    this.settingsChanged();
    this.timer = setInterval(() => void this.refresh(), POLL_MS);
    this.timer.unref?.();
  }

  stop(): void {
    clearInterval(this.timer);
  }

  settingsChanged(): void {
    const { url, token } = this.access();
    if (`${url} ${token}` === this.account) return;
    this.account = `${url} ${token}`;
    this.status = "";
    this.found.clear();
    if (url && token) void this.refresh();
    else this.changed();
  }

  owns(id: string): boolean {
    return id.startsWith(PREFIX);
  }

  lights(): Light[] {
    return [...this.found.values()];
  }

  async ready(id: string): Promise<LampState | null> {
    const light = this.found.get(id);
    if (light?.status !== "online") await this.refresh();
    const now = this.found.get(id);
    return now?.status === "online" ? now.now : null;
  }

  async apply(id: string, change: LightChange): Promise<boolean> {
    if ("timer" in change) return false;
    const { url, token } = this.access();
    const light = this.found.get(id);
    if (!light?.now || !url || !token) return false;
    const data: Record<string, unknown> = { entity_id: id.slice(PREFIX.length) };
    if ("percent" in change) {
      if (light.now.percent === undefined) return false;
      data.brightness_pct = change.percent;
    } else if ("white" in change) {
      if (light.now.white === undefined || !light.kelvin) return false;
      const [min, max] = light.kelvin;
      data.color_temp_kelvin = Math.round(min + ((max - min) * change.white) / 100);
    } else if ("hue" in change) {
      if (!light.now.colour) return false;
      data.hs_color = [change.hue, 100];
    }
    try {
      await this.fetch(url, token, `/api/services/light/${"on" in change && !change.on ? "turn_off" : "turn_on"}`, "POST", data);
    } catch (e) {
      this.warn("switching", e);
      return false;
    }
    // Home Assistant tells the new state a moment later; until then what was asked for counts.
    light.now = {
      ...light.now,
      on: !("on" in change) || change.on,
      ...("percent" in change ? { percent: change.percent } : {}),
      ...("white" in change ? { white: change.white, coloured: false } : {}),
      ...("hue" in change ? { colour: { hue: change.hue, saturation: 100 }, coloured: true } : {}),
    };
    return true;
  }

  private access() {
    const s = this.ctx.getSettings();
    return { url: String(s.haUrl ?? "").trim(), token: String(s.haToken ?? "").trim() };
  }

  private async refresh(): Promise<void> {
    const { url, token } = this.access();
    if (!url || !token) return;
    const account = this.account;
    try {
      const all = await this.fetch(url, token, "/api/states", "GET");
      if (account !== this.account) return;
      const entities = (Array.isArray(all) ? (all as Entity[]) : []).filter((e) => typeof e?.entity_id === "string" && e.entity_id.startsWith("light."));
      const next = new Map(entities.map((e) => {
        const light = this.read(e);
        return [light.id, light] as const;
      }));
      this.found = next;
      this.say(this.ctx.t("plugin.smart-home.ha.connected", { n: next.size }));
    } catch (e) {
      if (account !== this.account) return;
      for (const light of this.found.values()) light.status = "offline";
      const refused = e instanceof Error && /\b40[13]\b/.test(e.message);
      const status = this.ctx.t(refused ? "plugin.smart-home.ha.refused" : "plugin.smart-home.ha.unreachable");
      if (status !== this.status) this.warn("reading the lamps", e);
      this.say(status);
    }
    this.changed();
  }

  private read(e: Entity): Light & { kelvin?: [number, number] } {
    const id = PREFIX + String(e.entity_id);
    const a = e.attributes ?? {};
    const before = this.found.get(id)?.now;
    const modes = Array.isArray(a.supported_color_modes) ? a.supported_color_modes.map(String) : [];
    const on = e.state === "on";
    const number = (v: unknown) => (typeof v === "number" && Number.isFinite(v) ? v : undefined);
    const min = number(a.min_color_temp_kelvin);
    const max = number(a.max_color_temp_kelvin);
    const kelvin: [number, number] | undefined = modes.includes("color_temp") && min && max && max > min ? [min, max] : undefined;
    const now = number(a.color_temp_kelvin);
    const hs = Array.isArray(a.hs_color) ? a.hs_color.map(Number) : undefined;
    const dims = modes.some((m) => m !== "onoff" && m !== "unknown") || number(a.brightness) !== undefined;
    const bright = number(a.brightness);
    // A lamp that is off reports neither brightness nor colour: it keeps what it had.
    const state: LampState = {
      on,
      ...(dims ? { percent: bright === undefined ? (before?.percent ?? 100) : Math.max(1, Math.round((bright / 255) * 100)) } : {}),
      ...(kelvin ? { white: now === undefined ? (before?.white ?? 0) : Math.max(0, Math.min(100, Math.round(((now - kelvin[0]) / (kelvin[1] - kelvin[0])) * 100))) } : {}),
      ...(modes.some((m) => ["hs", "xy", "rgb", "rgbw", "rgbww"].includes(m))
        ? { colour: hs ? { hue: Math.round(hs[0] ?? 0) % 360, saturation: Math.round(hs[1] ?? 100) } : (before?.colour ?? { hue: 0, saturation: 100 }) }
        : {}),
      coloured: on ? ["hs", "xy", "rgb", "rgbw", "rgbww"].includes(String(a.color_mode)) : (before?.coloured ?? false),
    };
    return {
      id,
      name: typeof a.friendly_name === "string" && a.friendly_name ? a.friendly_name : String(e.entity_id).slice(6),
      status: e.state === "unavailable" || e.state === "unknown" ? "offline" : "online",
      lamp: true,
      now: state,
      ...(kelvin ? { kelvin } : {}),
    };
  }

  private say(status: string): void {
    if (status === this.status) return;
    this.status = status;
    this.ctx.saveSettings({ haStatus: status });
  }

  private warn(what: string, e: unknown): void {
    const http = e instanceof Error ? /^Home Assistant HTTP \d+$/.exec(e.message)?.[0] : undefined;
    this.ctx.log("warn", `Home Assistant, ${what}: ${http ?? "no answer"}`); // Anything else might quote the address.
  }
}
