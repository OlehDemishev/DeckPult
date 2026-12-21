// The limits of docs/EDITOR.md ("Layout document"), checked before the app sees the document, plus warnings about what
// the deck will show differently. Byte counts are UTF-8 bytes, not characters.
import { type Screen, autoMode, pageGrid } from "../geometry/screen";
import type { MessageKey } from "../i18n";
import { usAsciiProblems } from "../hid/text";
import { overlaps } from "./commands";
import {
  ID_PATTERN,
  MAX_KEYCODES,
  MAX_PAGES,
  MAX_TEXT_BYTES,
  MAX_TILES,
  actionType,
  pageMode,
  placeOf,
  tileKind,
  utf8Bytes,
} from "./doc";
import { MAX_ENVELOPE_BYTES, layoutPageEnvelopeSize } from "./protoSize";
import {
  FORMAT,
  KIND,
  SWIPE_ACT,
  SWIPE_ACTIONS,
  SWIPE_DIRECTIONS,
  type HidAction,
  type LayoutDoc,
  type Page,
  type Tile,
  enumNumber,
} from "./types";

export interface Issue {
  level: "error" | "warning";
  key: MessageKey;
  params?: Record<string, string | number>;
  pageIndex?: number;
  keyId?: string;
}

export const ICON_ID_PATTERN = /^(sym:[a-z_]{1,19}|i-[0-9a-f]{20})$/;

export function checkText(text: string, max = MAX_TEXT_BYTES): { bytes: number; ok: boolean } {
  const bytes = utf8Bytes(text);
  return { bytes, ok: bytes <= max };
}

export function validate(doc: LayoutDoc, screen: Screen | null): Issue[] {
  const issues: Issue[] = [];
  const err = (key: MessageKey, extra: Partial<Issue> = {}) => issues.push({ level: "error", key, ...extra });
  const warn = (key: MessageKey, extra: Partial<Issue> = {}) => issues.push({ level: "warning", key, ...extra });

  if (doc.format !== FORMAT) {
    err("editor.problem.format");
    return issues;
  }
  if (doc.pages.length < 1) err("editor.problem.no_pages");
  if (doc.pages.length > MAX_PAGES) err("editor.problem.too_many_pages", { params: { max: MAX_PAGES } });

  const ids = new Set<string>();
  doc.pages.forEach((page, pageIndex) => {
    const id = page.pageId ?? "";
    if (!ID_PATTERN.test(id)) err("editor.problem.page_id", { pageIndex, params: { id } });
    else if (ids.has(id)) err("editor.problem.page_id_duplicate", { pageIndex, params: { id } });
    ids.add(id);
  });
  if (doc.startPageId && !ids.has(doc.startPageId)) err("editor.problem.start_page");

  doc.pages.forEach((page, pageIndex) => checkPage(doc, page, pageIndex, screen, ids, err, warn));
  return issues;
}

type Report = (key: MessageKey, extra?: Partial<Issue>) => void;

function checkPage(doc: LayoutDoc, page: Page, pageIndex: number, screen: Screen | null, pageIds: Set<string>, err: Report, warn: Report) {
  const name = page.name ?? "";
  const nameBytes = utf8Bytes(name);
  if (nameBytes > MAX_TEXT_BYTES) err("editor.problem.name_too_long", { pageIndex, params: { bytes: nameBytes, max: MAX_TEXT_BYTES } });
  const cols = page.cols ?? 0;
  const rows = page.rows ?? 0;
  const gridOk = (cols === 0 && rows === 0) || (cols >= 1 && cols <= 8 && rows >= 1 && rows <= 8);
  if (!gridOk) err("editor.problem.grid_values", { pageIndex });

  const tiles = page.tiles ?? [];
  const ordered = !!screen && (pageMode(page) ?? autoMode(screen)) !== "grid";
  if (tiles.length > MAX_TILES) err("editor.problem.too_many_tiles", { pageIndex, params: { max: MAX_TILES } });
  // The app checks tiles against cols x rows, or 8 x 8 when the deck chooses; the deck shows only its own grid.
  const contractGrid = gridOk ? (cols ? { cols, rows } : { cols: 8, rows: 8 }) : null;
  const shownGrid = screen && gridOk ? pageGrid(screen, cols, rows) : null;
  const seen = new Set<string>();
  tiles.forEach((tile, i) => {
    const keyId = tile.keyId ?? "";
    const at = { pageIndex, keyId };
    if (!ID_PATTERN.test(keyId)) err("editor.problem.tile_id", { ...at, params: { id: keyId } });
    else if (seen.has(keyId)) err("editor.problem.tile_id_duplicate", { ...at, params: { id: keyId } });
    seen.add(keyId);
    const cs = tile.colSpan ?? 1;
    const rs = tile.rowSpan ?? 1;
    if (cs < 1 || cs > 2 || rs < 1 || rs > 2) err("editor.problem.span", at);
    const p = placeOf(tile);
    if (contractGrid && (p.col + p.colSpan > contractGrid.cols || p.row + p.rowSpan > contractGrid.rows))
      err("editor.problem.outside_grid", at);
    else if (shownGrid && !ordered && (p.col >= shownGrid.cols || p.row >= shownGrid.rows)) warn("editor.warning.not_shown", at);
    for (let j = 0; j < i; j++) {
      if (overlaps(placeOf(tiles[j]!), p)) {
        err("editor.problem.overlap", at);
        break;
      }
    }
    checkTile(tile, at, pageIds, err, warn);
  });

  const swipeDirs = new Set<number>();
  for (const sw of page.swipes ?? []) {
    const dir = enumNumber(sw.direction, SWIPE_DIRECTIONS);
    if (dir < 1 || dir > 4 || swipeDirs.has(dir)) err("editor.problem.swipe_dir", { pageIndex });
    swipeDirs.add(dir);
    const act = enumNumber(sw.action, SWIPE_ACTIONS);
    if (act === SWIPE_ACT.open_page && (!sw.targetPageId || !pageIds.has(sw.targetPageId)))
      err("editor.problem.swipe_target", { pageIndex, params: { id: sw.targetPageId ?? "" } });
    if (act === SWIPE_ACT.hid) {
      for (const a of sw.hidActions ?? []) checkAction(a, { pageIndex, keyId: "" }, err, warn);
    }
  }

  const size = layoutPageEnvelopeSize(page, pageIndex);
  if (size > MAX_ENVELOPE_BYTES) err("editor.problem.page_too_large", { pageIndex, params: { bytes: size, max: MAX_ENVELOPE_BYTES } });
  void doc;
}

function checkTile(tile: Tile, at: { pageIndex: number; keyId: string }, pageIds: Set<string>, err: Report, warn: Report) {
  const labels = [tile.label ?? "", tile.toggleOn?.label ?? ""];
  for (const label of labels) {
    const bytes = utf8Bytes(label);
    if (bytes > MAX_TEXT_BYTES) err("editor.problem.label_too_long", { ...at, params: { bytes, max: MAX_TEXT_BYTES } });
  }
  for (const icon of [tile.iconId, tile.toggleOn?.iconId]) {
    if (icon && !ICON_ID_PATTERN.test(icon)) warn("editor.warning.icon_unknown", at);
  }
  if (tileKind(tile) === KIND.folder && tile.targetPageId && !pageIds.has(tile.targetPageId))
    err("editor.problem.folder_target", { ...at, params: { id: tile.targetPageId } });
  for (const a of [...(tile.hidActions ?? []), ...(tile.toggleOn?.hidActions ?? [])]) checkAction(a, at, err, warn);
}

function checkAction(a: HidAction, at: { pageIndex: number; keyId: string }, err: Report, warn: Report) {
  const type = actionType(a);
  if (type === "hotkey" && (a.hotkey?.keycodes ?? []).length > MAX_KEYCODES)
    err("editor.problem.keycodes", { ...at, params: { max: MAX_KEYCODES } });
  if (type === "text") {
    const bad = usAsciiProblems(a.text ?? "");
    if (bad.length) warn("editor.warning.text_not_us", { ...at, params: { chars: bad.join(" ") } });
  }
}

export function hasErrors(issues: readonly Issue[]): boolean {
  return issues.some((i) => i.level === "error");
}
