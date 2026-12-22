// Bundled starter packs from ../presets/*.json, reflowed for any deck and adapted for macOS or Windows.
import type { HostAction } from "../bridge/types";
import { type Screen, autoGrid, autoMode } from "../geometry/screen";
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

/** A lamp a pack is filled with. Without `can` (or while the lamp has never answered) it gets every control. */
export interface PackLamp {
  value: string;
  label: string;
  state?: string;
  can?: Partial<Record<"dim" | "white" | "colour" | "timer", boolean>>;
}

/** The id in a pack's action: a number for `$lamp1`…, "each" for `$lamp`, which stands on the page made once per lamp. */
const lampSlot = (action: HostAction | undefined): number | "each" => {
  const id = action?.kind === "plugin" ? /^\$lamp(\d*)$/.exec(String(action.params.deviceId ?? "")) : null;
  return id ? (id[1] ? Number(id[1]) : "each") : 0;
};

const NEEDS: Record<string, keyof NonNullable<PackLamp["can"]>> = { lamp_brightness: "dim", lamp_white: "white", lamp_colour: "colour", lamp_timer: "timer" };

function canDo(lamp: PackLamp | undefined, action: HostAction | undefined): boolean {
  const need = action?.kind === "plugin" ? NEEDS[action.actionId] : undefined;
  if (!need || !lamp?.can || (lamp.state !== "online" && !Object.values(lamp.can).some(Boolean))) return true;
  return lamp.can[need] === true;
}

const isColour = (action: HostAction | undefined) => action?.kind === "plugin" && action.actionId === "lamp_colour";

/** "Lamp: colours" of the pack for the lamp "Desk": "Desk: colours", also if the lamp's name is long. */
export function devicePageName(template: string, name: string): string {
  const rest = template.replace(/^Lamp/, "");
  return cutToBytes(name, MAX_TEXT_BYTES - new TextEncoder().encode(rest).length) + rest;
}

const withLamp = (action: HostAction, id: string): HostAction => (action.kind === "plugin" ? { ...action, params: { ...action.params, deviceId: id } } : action);

/**
 * Puts the user's lamps into a pack. Tiles for lamps they do not have go, and tiles for what a lamp cannot do; without any
 * lamp, those of the first stay to be chosen. A page about `$lamp` is made once per lamp, its key ids numbered.
 */
export function fillLamps(preset: PresetPack, lamps: readonly PackLamp[]): PresetPack {
  const bindings: Record<string, HostAction> = {};
  const list: ReadonlyArray<PackLamp | undefined> = lamps.length ? lamps : [undefined];
  const actionOf = (tile: Tile) => preset.bindings?.[tile.keyId ?? ""];
  const perLamp = preset.layout.pages.filter((p) => (p.tiles ?? []).some((t) => lampSlot(actionOf(t)) === "each"));
  // A page of colours is only for a lamp that has colours.
  const hasPage = (page: Page, lamp: PackLamp | undefined) => (page.tiles ?? []).every((t) => canDo(lamp, actionOf(t)) || !isColour(actionOf(t)));
  const pages = preset.layout.pages.flatMap((page): Page[] => {
    if (perLamp.includes(page)) {
      return list.flatMap((lamp, i): Page[] => {
        if (!hasPage(page, lamp)) return [];
        const numbered = (id: string) => (perLamp.some((p) => p.pageId === id) ? `${id}-${i + 1}` : id);
        const tiles = (page.tiles ?? []).flatMap((tile): Tile[] => {
          const action = actionOf(tile);
          const target = perLamp.find((p) => p.pageId === tile.targetPageId);
          if (!canDo(lamp, action) || (target && !hasPage(target, lamp))) return [];
          const keyId = `${tile.keyId}-${i + 1}`;
          if (action) bindings[keyId] = lampSlot(action) === "each" ? withLamp(action, lamp?.value ?? "") : action;
          return [
            {
              ...tile,
              keyId,
              ...(lamp && tile.label === "Lamp" ? { label: cutToBytes(lamp.label, MAX_TEXT_BYTES) } : {}),
              ...(tile.targetPageId ? { targetPageId: numbered(tile.targetPageId) } : {}),
            },
          ];
        });
        return [{ ...page, pageId: numbered(page.pageId ?? ""), name: lamp ? devicePageName(page.name ?? "", lamp.label) : page.name, tiles }];
      });
    }
    const tiles = (page.tiles ?? []).flatMap((tile): Tile[] => {
      const action = actionOf(tile);
      const slot = Number(lampSlot(action));
      const lamp = lamps[slot - 1];
      if (slot > list.length) return [];
      if (action) bindings[tile.keyId!] = slot ? withLamp(action, lamp?.value ?? "") : action;
      return [lamp && tile.label === `Lamp ${slot}` ? { ...tile, label: cutToBytes(lamp.label, MAX_TEXT_BYTES) } : tile];
    });
    return [{ ...page, tiles }];
  });
  return { ...preset, layout: { ...preset.layout, pages }, bindings };
}

/** Larger tiles for the controls used most on the devices' pages, if the page needs no second one for that. */
export function enlargeControls(preset: PresetPack, screen: Screen): PresetPack {
  if (autoMode(screen) !== "grid") return preset;
  const grid = autoGrid(screen);
  const size = (tile: Tile) => {
    const key = (tile.keyId ?? "").replace(/-\d+$/, "");
    return key === "brightness" ? { colSpan: 2, rowSpan: 2 } : key === "power" || key === "tone" ? { colSpan: 2 } : {};
  };
  const pages = preset.layout.pages.map((page) => {
    if (!page.tiles?.some((t) => /^power-\d+$/.test(t.keyId ?? ""))) return page;
    const large = page.tiles.map((t): Tile => ({ ...t, ...size(t) }));
    const places = large.reduce((sum, t) => sum + (t.colSpan ?? 1) * (t.rowSpan ?? 1), 0);
    return places <= grid.cols * grid.rows ? { ...page, tiles: large } : page;
  });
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
