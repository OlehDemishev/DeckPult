// Reading and writing the parts of a layout document the editor understands. Writers keep every field they do not
// touch and leave default values out, as the canonical proto3 JSON form does.
import { ROTATIONS, type Rotation } from "../geometry/screen";
import type { Mode } from "../geometry/screen";
import {
  type HidAction,
  KIND,
  type LayoutDoc,
  MEDIA_KEYS,
  PAGE_MODES,
  type Page,
  TILE_KINDS,
  type Tile,
  type ToggleOn,
  enumNumber,
} from "./types";

export const MAX_PAGES = 32;
export const MAX_TILES = 64;
export const MAX_ID_BYTES = 23;
export const MAX_TEXT_BYTES = 47;
export const MAX_KEYCODES = 6;
export const MAX_DELAY_MS = 60_000;

const MODE_NAMES: Record<number, Mode> = { 1: "grid", 2: "ring", 3: "carousel", 4: "single" };
const MODE_ENUM: Record<Mode, string> = {
  grid: "PAGE_MODE_GRID",
  ring: "PAGE_MODE_RING",
  carousel: "PAGE_MODE_CAROUSEL",
  single: "PAGE_MODE_SINGLE_WIDGET",
};

/** The page's mode, or null when the deck chooses (unspecified or a value this editor does not know). */
export function pageMode(page: Page): Mode | null {
  return MODE_NAMES[enumNumber(page.mode, PAGE_MODES)] ?? null;
}

export function modeValue(mode: Mode | null): string | undefined {
  return mode ? MODE_ENUM[mode] : undefined;
}

export function tileKind(tile: Tile): number {
  return enumNumber(tile.kind, TILE_KINDS);
}

export function kindValue(kind: number): string | undefined {
  return kind ? TILE_KINDS[kind] : undefined;
}

export type ActionType = "hotkey" | "text" | "media";

/** Which kind of HID action this is; null if it is one this editor does not know (kept unchanged). */
export function actionType(a: HidAction): ActionType | null {
  const keys = Object.keys(a);
  if (keys.length !== 1) return keys.length === 0 ? null : null;
  const k = keys[0];
  if (k === "hotkey" && typeof a.hotkey === "object" && a.hotkey !== null) {
    const extra = Object.keys(a.hotkey).filter((f) => f !== "modifiers" && f !== "keycodes");
    return extra.length ? null : "hotkey";
  }
  if (k === "text" && typeof a.text === "string") return "text";
  if (k === "media" && enumNumber(a.media, MEDIA_KEYS) > 0) return "media";
  return null;
}

export function mediaNumber(a: HidAction): number {
  return enumNumber(a.media, MEDIA_KEYS);
}

export function mediaValue(n: number): string {
  return MEDIA_KEYS[n] ?? "MEDIA_KEY_UNSPECIFIED";
}

const EDITABLE_KINDS = new Set<number>([KIND.none, KIND.hid, KIND.host, KIND.folder, KIND.toggle, KIND.widget, KIND.encoder]);
const TILE_FIELDS = new Set([
  "keyId", "col", "row", "colSpan", "rowSpan", "kind", "label", "iconId", "bgColor", "hidActions", "delaysMs",
  "targetPageId", "toggleOn",
]);
const TOGGLE_FIELDS = new Set(["label", "iconId", "bgColor", "hidActions", "delaysMs"]);

/**
 * Whether the editor may change this tile. Tiles of Phase 4 kinds (apps, URLs, scripts, widgets, encoders), with
 * actions or fields it does not know, stay exactly as they are; they can still be moved and deleted.
 */
export function isEditable(tile: Tile): boolean {
  if (!EDITABLE_KINDS.has(tileKind(tile))) return false;
  if (Object.keys(tile).some((k) => !TILE_FIELDS.has(k))) return false;
  if (!(tile.hidActions ?? []).every((a) => actionType(a) !== null)) return false;
  const on = tile.toggleOn;
  if (on) {
    if (Object.keys(on).some((k) => !TOGGLE_FIELDS.has(k))) return false;
    if (!(on.hidActions ?? []).every((a) => actionType(a) !== null)) return false;
  }
  return true;
}

export interface Place {
  col: number;
  row: number;
  colSpan: number;
  rowSpan: number;
}

export function placeOf(tile: Tile): Place {
  return {
    col: tile.col ?? 0,
    row: tile.row ?? 0,
    colSpan: (tile.colSpan ?? 1) >= 2 ? 2 : 1,
    rowSpan: (tile.rowSpan ?? 1) >= 2 ? 2 : 1,
  };
}

/** Sets a field, or removes it when it holds the default value (proto3 JSON leaves defaults out). */
export function setField<T extends object, K extends keyof T & string>(obj: T, key: K, value: T[K] | undefined): T {
  const copy = { ...obj } as T;
  const isDefault =
    value === undefined ||
    value === null ||
    value === 0 ||
    value === "" ||
    value === false ||
    (Array.isArray(value) && value.length === 0);
  if (isDefault) delete copy[key];
  else copy[key] = value;
  return copy;
}

export function withPlace(tile: Tile, p: Place): Tile {
  let t = setField(tile, "col", p.col);
  t = setField(t, "row", p.row);
  t = setField(t, "colSpan", p.colSpan);
  return setField(t, "rowSpan", p.rowSpan);
}

/** A sequence step: one HID action and the pause after it. */
export interface Step {
  action: HidAction;
  delayMs: number;
}

export function stepsOf(source: Tile | ToggleOn): Step[] {
  const actions = source.hidActions ?? [];
  const delays = source.delaysMs ?? [];
  return actions.map((action, i) => ({ action, delayMs: delays[i] ?? 0 }));
}

/** Writes steps back: delaysMs only when some delay is set, then one per action. */
export function withSteps<T extends Tile | ToggleOn>(target: T, steps: readonly Step[]): T {
  let t = setField(target, "hidActions", steps.map((s) => s.action));
  const delays = steps.map((s) => Math.max(0, Math.round(s.delayMs)));
  t = setField(t, "delaysMs", delays.some((d) => d > 0) ? delays : undefined);
  return t;
}

/** Text that the user can see, typed in UTF-8 bytes (labels and names are limited in bytes, not characters). */
export function utf8Bytes(text: string): number {
  return new TextEncoder().encode(text).length;
}

/** Cuts text to at most `max` UTF-8 bytes without splitting a character. */
export function cutToBytes(text: string, max: number): string {
  let out = "";
  let bytes = 0;
  for (const ch of text) {
    const n = utf8Bytes(ch);
    if (bytes + n > max) break;
    out += ch;
    bytes += n;
  }
  return out;
}

export const ID_PATTERN = /^[A-Za-z0-9_-]{1,23}$/;

/** A new id from `base` that is not in `taken`: base, base-2, base-3 ... (ids are at most 23 bytes). */
export function uniqueId(base: string, taken: ReadonlySet<string>): string {
  const clean = base.replace(/[^A-Za-z0-9_-]+/g, "-").replace(/^-+|-+$/g, "").slice(0, MAX_ID_BYTES) || "id";
  if (!taken.has(clean)) return clean;
  for (let n = 2; ; n++) {
    const suffix = `-${n}`;
    const id = clean.slice(0, MAX_ID_BYTES - suffix.length) + suffix;
    if (!taken.has(id)) return id;
  }
}

export function pageIds(doc: LayoutDoc): Set<string> {
  return new Set(doc.pages.map((p) => p.pageId ?? ""));
}

export function tileIds(page: Page): Set<string> {
  return new Set((page.tiles ?? []).map((t) => t.keyId ?? ""));
}

/** A tile id for a new tile on this page: t1, t2, ... */
export function newTileId(page: Page): string {
  const taken = tileIds(page);
  for (let n = 1; ; n++) if (!taken.has(`t${n}`)) return `t${n}`;
}

export function newPageId(doc: LayoutDoc): string {
  const taken = pageIds(doc);
  for (let n = doc.pages.length + 1; ; n++) if (!taken.has(`page-${n}`)) return `page-${n}`;
}

/** How the deck stands; anything unexpected counts as not turned. */
export function rotationOf(doc: LayoutDoc | null): Rotation {
  return ROTATIONS.find((r) => r === doc?.rotation) ?? 0;
}

/** The start page: startPageId, or the first page when it is empty. */
export function startPageId(doc: LayoutDoc): string {
  return doc.startPageId || doc.pages[0]?.pageId || "";
}

export function findPage(doc: LayoutDoc, pageId: string): number {
  return doc.pages.findIndex((p) => p.pageId === pageId);
}

export function emptyDocument(name: string): LayoutDoc {
  return { format: 1, revision: 0, startPageId: "home", pages: [{ pageId: "home", name, tiles: [] }] };
}

export function cloneJson<T>(value: T): T {
  return JSON.parse(JSON.stringify(value)) as T;
}
