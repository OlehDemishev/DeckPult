// Lamps as the smart-home plugin lists them for the editor (plugins/smart-home/home.ts), whatever they are connected through.
// There are no keys in it.
export interface Lamp {
  value: string;
  label: string;
  source: "tuya" | "matter" | "ha";
  state: "online" | "offline" | "wrong_key" | "no_key";
  can: { dim: boolean; white: boolean; colour: boolean; timer?: boolean };
  /** Tuya lamps only. */
  ip?: string;
  version?: string;
}

export const LAMP_PLUGIN = "smart-home";

/** The pack with the lamps' page, and what the tile that opens it shows. */
export const HOME_PACK = "home-smart";
export const HOME_TILE = { kind: "plugin", pluginId: LAMP_PLUGIN, actionId: "lamps_page", params: {} } as const;

export function lampsFrom(settings: Record<string, unknown>): Lamp[] {
  return listFrom(settings.lights) as Lamp[];
}

/** Lamps a tile can switch. One without a key was only seen on the network. */
export const usable = (lamps: readonly Lamp[]) => lamps.filter((l) => l.state !== "no_key");

/** Options a plugin keeps in one of its settings: a JSON list of `{value, label}`. */
export function listFrom(raw: unknown): Array<{ value: string; label: string }> {
  try {
    const list: unknown = JSON.parse(typeof raw === "string" && raw ? raw : "[]");
    return Array.isArray(list) ? list.filter((o) => typeof o?.value === "string" && typeof o?.label === "string") : [];
  } catch {
    return [];
  }
}

export type TuyaOrder =
  | { do: "search" }
  | { do: "fetch"; accessId: string; accessSecret: string; region: string }
  | { do: "add"; id: string; key: string; name?: string; ip?: string };
export type HomeOrder = { do: "rename"; id: string; name: string } | { do: "remove"; id: string };

/** The settings that give the plugin an order. The time makes the same order twice two orders. */
export const tuyaOrder = (order: TuyaOrder, now = Date.now()) => ({ tuyaOrder: JSON.stringify({ ...order, n: now }) });
export const homeOrder = (order: HomeOrder, now = Date.now()) => ({ homeOrder: JSON.stringify({ ...order, n: now }) });
