// Bundled starter packs from ../presets/*.json, reflowed for any deck and adapted for macOS or Windows.
import type { HostAction } from "../bridge/types";
import type { Screen } from "../geometry/screen";
import type { Platform } from "../hid/keys";
import { MAX_PAGES, MAX_TEXT_BYTES, cloneJson, cutToBytes, setField, uniqueId } from "../model/doc";
import { type ReflowResult, reflowLayout } from "../model/reflow";
import { MODIFIER, type HidAction, type LayoutDoc, type Page, type Tile } from "../model/types";

export type PresetCategory = "creator" | "professions" | "home";

export interface PresetPack {
  presetVersion: number;
  id: string;
  category: PresetCategory;
  apps: string[];
  adaptPrimaryModifier?: boolean;
  layout: LayoutDoc;
  /** What tiles do on the computer, by key id (unique in the pack). The lamp ids `$lamp1`, `$lamp2`… stand for the user's lamps. */
  bindings?: Record<string, HostAction>;
}

const modules = import.meta.glob<PresetPack>("../../../../presets/*.json", { eager: true, import: "default" });

const ORDER: readonly string[] = [
  "creator-video-editing",
  "creator-streaming-obs",
  "creator-photo-design",
  "creator-audio-podcast",
  "prof-developer",
  "prof-ai-workflow",
  "prof-office-meetings",
  "prof-system-media",
  "home-smart",
];

export const PRESETS: readonly PresetPack[] = Object.values(modules).sort((a, b) => {
  const ai = ORDER.indexOf(a.id);
  const bi = ORDER.indexOf(b.id);
  if (ai >= 0 && bi >= 0) return ai - bi;
  if (ai >= 0) return -1;
  if (bi >= 0) return 1;
  return a.id.localeCompare(b.id);
});

export function presetsByCategory(category: PresetCategory): PresetPack[] {
  return PRESETS.filter((p) => p.category === category);
}

export function presetTileCount(preset: PresetPack): number {
  return preset.layout.pages.reduce((sum, p) => sum + (p.tiles?.length ?? 0), 0);
}

const lampSlot = (action: HostAction | undefined): number => {
  const id = action?.kind === "plugin" ? /^\$lamp(\d+)$/.exec(String(action.params.deviceId ?? "")) : null;
  return id ? Number(id[1]) : 0;
};

/** Puts the user's lamps into a pack. Tiles for lamps they do not have go; without any, those of the first stay to be chosen. */
export function fillLamps(preset: PresetPack, lamps: ReadonlyArray<{ value: string; label: string }>): PresetPack {
  const bindings: Record<string, HostAction> = {};
  const pages = preset.layout.pages.map((page) => ({
    ...page,
    tiles: (page.tiles ?? []).flatMap((tile): Tile[] => {
      const action = preset.bindings?.[tile.keyId ?? ""];
      const slot = lampSlot(action);
      const lamp = lamps[slot - 1];
      if (slot > Math.max(1, lamps.length)) return [];
      if (action) bindings[tile.keyId!] = slot && action.kind === "plugin" ? { ...action, params: { ...action.params, deviceId: lamp?.value ?? "" } } : action;
      return [lamp && tile.label === `Lamp ${slot}` ? { ...tile, label: cutToBytes(lamp.label, MAX_TEXT_BYTES) } : tile];
    }),
  }));
  return { ...preset, layout: { ...preset.layout, pages }, bindings };
}

/** The pack with lamp tiles two places wide, so that a finger can set the brightness more finely. */
export function widenLamps(preset: PresetPack): PresetPack {
  const wide = (tile: Tile) => /^lamp\d+$/.test(tile.keyId ?? "");
  const pages = preset.layout.pages.map((page) => ({ ...page, tiles: (page.tiles ?? []).map((t) => (wide(t) ? { ...t, colSpan: 2 } : t)) }));
  return { ...preset, layout: { ...preset.layout, pages } };
}

function adaptAction(action: HidAction): HidAction {
  const hk = action.hotkey;
  if (!hk || !hk.modifiers) return action;
  // On Windows, primary app shortcuts use Ctrl instead of Cmd (GUI), except Cmd+Space launcher.
  const isLauncher = hk.modifiers === MODIFIER.gui && hk.keycodes?.length === 1 && hk.keycodes[0] === 44;
  if (isLauncher || !(hk.modifiers & MODIFIER.gui) || hk.modifiers & MODIFIER.ctrl) return action;
  return { ...action, hotkey: { ...hk, modifiers: (hk.modifiers & ~MODIFIER.gui) | MODIFIER.ctrl } };
}

function adaptTile(tile: Tile): Tile {
  let next = tile;
  if (tile.hidActions?.length) next = { ...next, hidActions: tile.hidActions.map(adaptAction) };
  if (tile.toggleOn?.hidActions?.length) {
    next = { ...next, toggleOn: { ...tile.toggleOn, hidActions: tile.toggleOn.hidActions.map(adaptAction) } };
  }
  return next;
}

/** Clones and adapts a preset's layout for the target platform and deck screen. */
export function preparePreset(
  preset: PresetPack,
  platform: Platform,
  screen: Screen,
  meta: { layoutId?: string; revision?: number },
  splitName: (name: string, n: number) => string,
): ReflowResult {
  const doc = cloneJson(preset.layout);
  if (preset.adaptPrimaryModifier && platform === "windows") {
    doc.pages = doc.pages.map((p) => ({ ...p, tiles: (p.tiles ?? []).map(adaptTile) }));
  }
  return reflowLayout(doc, screen, meta, splitName);
}

/** Appends a preset's pages into an existing layout, keeping every pageId unique and rewriting folder links. */
export function appendPresetPages(doc: LayoutDoc, incoming: LayoutDoc): { doc: LayoutDoc; firstAddedIndex: number } | null {
  if (doc.pages.length + incoming.pages.length > MAX_PAGES) return null;
  const taken = new Set(doc.pages.map((p) => p.pageId ?? "").filter(Boolean));
  const idMap = new Map<string, string>();
  const renamed: Page[] = incoming.pages.map((p) => {
    const oldId = p.pageId ?? "";
    const id = oldId && !taken.has(oldId) ? oldId : uniqueId(oldId || "page", taken);
    taken.add(id);
    if (oldId) idMap.set(oldId, id);
    return { ...cloneJson(p), pageId: id };
  });
  const fixed: Page[] = renamed.map((p) => {
    const tiles = (p.tiles ?? []).map((t) =>
      t.targetPageId && idMap.has(t.targetPageId) ? setField(t, "targetPageId", idMap.get(t.targetPageId)!) : t,
    );
    const swipes = p.swipes?.map((s) =>
      s.targetPageId && idMap.has(s.targetPageId) ? { ...s, targetPageId: idMap.get(s.targetPageId)! } : s,
    );
    return swipes ? { ...p, tiles, swipes } : { ...p, tiles };
  });
  return {
    doc: { ...doc, pages: [...doc.pages, ...fixed] },
    firstAddedIndex: doc.pages.length,
  };
}
