// Tuya lamps as the smart-home plugin lists them for the editor (plugins/smart-home/tuya.ts). There are no keys in it.
export interface Lamp {
  value: string;
  label: string;
  ip: string;
  version: string;
  hasKey: boolean;
  state: "online" | "offline" | "wrong_key" | "no_key";
  can: { dim: boolean; white: boolean; colour: boolean };
}

export const LAMP_PLUGIN = "smart-home";

export function lampsFrom(settings: Record<string, unknown>): Lamp[] {
  return listFrom(settings.tuyaLamps) as Lamp[];
}

/** Options a plugin keeps in one of its settings: a JSON list of `{value, label}`. */
export function listFrom(raw: unknown): Array<{ value: string; label: string }> {
  try {
    const list: unknown = JSON.parse(typeof raw === "string" && raw ? raw : "[]");
    return Array.isArray(list) ? list.filter((o) => typeof o?.value === "string" && typeof o?.label === "string") : [];
  } catch {
    return [];
  }
}

export type LampOrder =
  | { do: "search" }
  | { do: "fetch"; accessId: string; accessSecret: string; region: string }
  | { do: "add"; id: string; key: string; name?: string; ip?: string }
  | { do: "rename"; id: string; name: string }
  | { do: "remove"; id: string };

/** The settings that give the plugin an order. The time makes the same order twice two orders. */
export const lampOrder = (order: LampOrder, now = Date.now()) => ({ tuyaOrder: JSON.stringify({ ...order, n: now }) });
