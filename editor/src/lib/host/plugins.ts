import type { PluginActionDef } from "../bridge/types";

/** What an action asks for on this tile: a dial turns some values itself. */
export const paramsFor = (action: PluginActionDef | undefined, dial = false) => (action?.params ?? []).filter((f) => !dial || !f.keyOnly);

export function defaultParams(action: PluginActionDef | undefined, dial = false): Record<string, unknown> {
  return Object.fromEntries(paramsFor(action, dial).filter((f) => f.defaultValue !== undefined).map((f) => [f.key, f.defaultValue]));
}
