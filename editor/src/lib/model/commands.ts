// Edits of a layout document. Every function is pure: it returns a new document (or null when the edit is not
// possible) and shares everything it did not change, so undo can keep whole documents.
import type { Mode } from "../geometry/screen";
import {
  type Place,
  type Step,
  MAX_PAGES,
  MAX_TILES,
  cloneJson,
  findPage,
  kindValue,
  modeValue,
  newPageId,
  newTileId,
  pageMode,
  placeOf,
  setField,
  tileIds,
  tileKind,
  uniqueId,
  withPlace,
  withSteps,
} from "./doc";
import { KIND, type LayoutDoc, type Page, type Tile, type ToggleOn } from "./types";

export interface Grid {
  cols: number;
  rows: number;
}

function replacePage(doc: LayoutDoc, index: number, page: Page): LayoutDoc {
  const pages = doc.pages.slice();
  pages[index] = page;
  return { ...doc, pages };
}

function tilesOf(page: Page): Tile[] {
  return page.tiles ?? [];
}

function withTiles(page: Page, tiles: Tile[]): Page {
  return { ...page, tiles };
}

// ---- Occupancy ------------------------------------------------------------------------------------------------------

export function overlaps(a: Place, b: Place): boolean {
  return a.col < b.col + b.colSpan && b.col < a.col + a.colSpan && a.row < b.row + b.rowSpan && b.row < a.row + a.rowSpan;
}

export function fits(p: Place, grid: Grid): boolean {
  return p.col >= 0 && p.row >= 0 && p.col + p.colSpan <= grid.cols && p.row + p.rowSpan <= grid.rows;
}

/** Tiles of the page (except `ignore`) that a tile at `p` would cover. */
export function coveredBy(page: Page, p: Place, ignore?: string): Tile[] {
  return tilesOf(page).filter((t) => t.keyId !== ignore && overlaps(placeOf(t), p));
}

/** First free cell in reading order for a tile of this size, or null. */
export function freeCell(page: Page, grid: Grid, colSpan = 1, rowSpan = 1, taken: Place[] = []): Place | null {
  const occupied = [...tilesOf(page).map(placeOf), ...taken];
  for (let row = 0; row + rowSpan <= grid.rows; row++)
    for (let col = 0; col + colSpan <= grid.cols; col++) {
      const p = { col, row, colSpan, rowSpan };
      if (!occupied.some((o) => overlaps(o, p))) return p;
    }
  return null;
}

/** Places tiles one after another in reading order (first fit). Returns null if they do not all fit. */
export function packInOrder(places: readonly Place[], grid: Grid): Place[] | null {
  const out: Place[] = [];
  for (const p of places) {
    const cs = Math.min(p.colSpan, grid.cols);
    const rs = Math.min(p.rowSpan, grid.rows);
    let spot: Place | null = null;
    for (let row = 0; !spot && row + rs <= grid.rows; row++)
      for (let col = 0; !spot && col + cs <= grid.cols; col++) {
        const c = { col, row, colSpan: cs, rowSpan: rs };
        if (!out.some((o) => overlaps(o, c))) spot = c;
      }
    if (!spot && (cs > 1 || rs > 1)) {
      for (let row = 0; !spot && row < grid.rows; row++)
        for (let col = 0; !spot && col < grid.cols; col++) {
          const c = { col, row, colSpan: 1, rowSpan: 1 };
          if (!out.some((o) => overlaps(o, c))) spot = c;
        }
    }
    if (!spot) return null;
    out.push(spot);
  }
  return out;
}

/** Ring, carousel and single pages show tiles in list order; their cells follow that order on the page's grid. */
export function isOrdered(page: Page, autoMode: Mode): boolean {
  return (pageMode(page) ?? autoMode) !== "grid";
}

/**
 * For ordered pages: puts tiles into the grid cells in list order. When they do not fit, the page grid grows (the
 * contract requires every tile inside the grid, also where the mode ignores positions).
 */
export function reflowOrdered(page: Page, grid: Grid): Page {
  const tiles = tilesOf(page);
  // With the grid left to the deck the app checks tiles against 8 x 8 (docs/EDITOR.md), which holds 64.
  // Keep the deck's own columns while they hold the tiles, so a later switch to a grid keeps the order.
  let g = page.cols ? grid : tiles.length <= grid.cols * 8 ? { cols: grid.cols, rows: 8 } : { cols: 8, rows: 8 };
  let explicit = false;
  while (tiles.length > g.cols * g.rows && (g.cols < 8 || g.rows < 8)) {
    g = g.cols <= g.rows * 1.6 && g.cols < 8 ? { cols: g.cols + 1, rows: g.rows } : { cols: g.cols, rows: g.rows + 1 };
    explicit = true;
  }
  const places = tiles.map((_, i) => ({ col: i % g.cols, row: Math.floor(i / g.cols), colSpan: 1, rowSpan: 1 }));
  let next: Page = withTiles(
    page,
    tiles.map((t, i) => {
      const p = placeOf(t);
      const q = places[i]!;
      return p.col === q.col && p.row === q.row && p.colSpan === 1 && p.rowSpan === 1 ? t : withPlace(t, q);
    }),
  );
  if (explicit && page.cols) next = { ...next, cols: g.cols, rows: g.rows };
  return next;
}

// ---- Tiles ----------------------------------------------------------------------------------------------------------

export function newTile(page: Page, place: Place): Tile {
  return withPlace({ keyId: newTileId(page), kind: kindValue(KIND.hid) }, place);
}

/** Adds an empty tile at `place` (or the first free cell). Returns the document and the new tile's id. */
export function addTile(
  doc: LayoutDoc,
  pageIndex: number,
  grid: Grid,
  ordered: boolean,
  place?: Place,
  template?: Tile,
): { doc: LayoutDoc; keyId: string } | null {
  const page = doc.pages[pageIndex];
  if (!page || tilesOf(page).length >= MAX_TILES) return null;
  let spot = place ?? freeCell(page, grid, template ? placeOf(template).colSpan : 1, template ? placeOf(template).rowSpan : 1);
  if (spot && (!fits(spot, grid) || coveredBy(page, spot).length)) spot = null;
  if (!spot && !ordered) spot = template ? freeCell(page, grid) : null;
  if (!spot && !ordered) return null;
  const keyId = template?.keyId && !tileIds(page).has(template.keyId) ? template.keyId : newTileId(page);
  const base: Tile = template ? { ...cloneJson(template), keyId } : { keyId, kind: kindValue(KIND.hid) };
  const tile = withPlace(base, spot ?? { col: 0, row: 0, colSpan: 1, rowSpan: 1 });
  let next: Page = withTiles(page, [...tilesOf(page), tile]);
  if (ordered) next = reflowOrdered(next, grid);
  return { doc: replacePage(doc, pageIndex, next), keyId };
}

export function updateTile(doc: LayoutDoc, pageIndex: number, keyId: string, change: (t: Tile) => Tile): LayoutDoc {
  const page = doc.pages[pageIndex];
  if (!page) return doc;
  const tiles = tilesOf(page).map((t) => (t.keyId === keyId ? change(t) : t));
  return replacePage(doc, pageIndex, withTiles(page, tiles));
}

export function deleteTile(doc: LayoutDoc, pageIndex: number, keyId: string, grid: Grid, ordered: boolean): LayoutDoc {
  const page = doc.pages[pageIndex];
  if (!page) return doc;
  let next = withTiles(page, tilesOf(page).filter((t) => t.keyId !== keyId));
  if (ordered) next = reflowOrdered(next, grid);
  return replacePage(doc, pageIndex, next);
}

/**
 * Moves a tile to `col,row` on a grid page. Dropping it exactly onto one tile of the same size swaps the two.
 * Returns null when the tile would leave the grid or cover others.
 */
export function moveTile(doc: LayoutDoc, pageIndex: number, keyId: string, col: number, row: number, grid: Grid): LayoutDoc | null {
  const page = doc.pages[pageIndex];
  const tile = page && tilesOf(page).find((t) => t.keyId === keyId);
  if (!page || !tile) return null;
  const from = placeOf(tile);
  const to = { ...from, col, row };
  if (from.col === col && from.row === row) return null;
  if (!fits(to, grid)) return null;
  const covered = coveredBy(page, to, keyId);
  if (covered.length === 0) return updateTile(doc, pageIndex, keyId, (t) => withPlace(t, to));
  const other = covered[0]!;
  const op = placeOf(other);
  if (covered.length === 1 && op.col === col && op.row === row && op.colSpan === from.colSpan && op.rowSpan === from.rowSpan) {
    const tiles = tilesOf(page).map((t) =>
      t.keyId === keyId ? withPlace(t, to) : t.keyId === other.keyId ? withPlace(t, { ...op, col: from.col, row: from.row }) : t,
    );
    return replacePage(doc, pageIndex, withTiles(page, tiles));
  }
  return null;
}

/** What a drop at col,row would do: move, swap or nothing. */
export function dropKind(page: Page, keyId: string, col: number, row: number, grid: Grid): "move" | "swap" | "invalid" {
  const tile = tilesOf(page).find((t) => t.keyId === keyId);
  if (!tile) return "invalid";
  const from = placeOf(tile);
  const to = { ...from, col, row };
  if (!fits(to, grid)) return "invalid";
  const covered = coveredBy(page, to, keyId);
  if (!covered.length) return "move";
  const op = placeOf(covered[0]!);
  return covered.length === 1 && op.col === col && op.row === row && op.colSpan === from.colSpan && op.rowSpan === from.rowSpan
    ? "swap"
    : "invalid";
}

export function resizeTile(doc: LayoutDoc, pageIndex: number, keyId: string, colSpan: number, rowSpan: number, grid: Grid): LayoutDoc | null {
  const page = doc.pages[pageIndex];
  const tile = page && tilesOf(page).find((t) => t.keyId === keyId);
  if (!page || !tile || colSpan < 1 || colSpan > 2 || rowSpan < 1 || rowSpan > 2) return null;
  const to = { ...placeOf(tile), colSpan, rowSpan };
  if (!fits(to, grid) || coveredBy(page, to, keyId).length) return null;
  return updateTile(doc, pageIndex, keyId, (t) => withPlace(t, to));
}

/** Moves a tile to another position in the list (ring, carousel and single pages). */
export function reorderTile(doc: LayoutDoc, pageIndex: number, keyId: string, toIndex: number, grid: Grid): LayoutDoc | null {
  const page = doc.pages[pageIndex];
  if (!page) return null;
  const tiles = tilesOf(page).slice();
  const from = tiles.findIndex((t) => t.keyId === keyId);
  const to = Math.max(0, Math.min(tiles.length - 1, toIndex));
  if (from < 0 || from === to) return null;
  const [tile] = tiles.splice(from, 1);
  tiles.splice(to, 0, tile!);
  return replacePage(doc, pageIndex, reflowOrdered(withTiles(page, tiles), grid));
}

// ---- Tile contents ----------------------------------------------------------------------------------------------

export type ActionKind = "none" | "keys" | "folder" | "back" | "toggle";

export function actionKind(tile: Tile): ActionKind {
  switch (tileKind(tile)) {
    case KIND.hid:
      return (tile.hidActions ?? []).length ? "keys" : "none";
    case KIND.folder:
      return tile.targetPageId ? "folder" : "back";
    case KIND.toggle:
      return "toggle";
    default:
      return "none";
  }
}

/** Changes what a tile does. Keeps the look; drops the fields the new kind does not use. */
export function setActionKind(tile: Tile, kind: ActionKind, firstOtherPage = ""): Tile {
  const current = actionKind(tile);
  if (current === kind) return tile;
  let t: Tile = { ...tile };
  delete t.targetPageId;
  if (kind !== "toggle") delete t.toggleOn;
  if (kind === "folder" || kind === "back" || kind === "none") {
    delete t.hidActions;
    delete t.delaysMs;
  }
  switch (kind) {
    case "none":
      return setField(t, "kind", kindValue(KIND.hid));
    case "keys":
      t = setField(t, "kind", kindValue(KIND.hid));
      return t.hidActions?.length ? t : withSteps(t, [{ action: { hotkey: {} }, delayMs: 0 }]);
    case "folder":
      t = setField(t, "kind", kindValue(KIND.folder));
      return setField(t, "targetPageId", firstOtherPage);
    case "back":
      return setField(t, "kind", kindValue(KIND.folder));
    case "toggle":
      t = setField(t, "kind", kindValue(KIND.toggle));
      if (!t.toggleOn) t = { ...t, toggleOn: { label: t.label ?? "" } };
      return { ...t, toggleOn: cleanToggle(t.toggleOn ?? {}) };
  }
}

export function cleanToggle(on: ToggleOn): ToggleOn {
  let o = setField(on, "label", on.label);
  o = setField(o, "iconId", o.iconId);
  return setField(o, "bgColor", o.bgColor);
}

export type LookTarget = "off" | "on";

export function setLook(tile: Tile, state: LookTarget, field: "label" | "iconId" | "bgColor", value: string | number | undefined): Tile {
  if (state === "on") {
    const on = setField({ ...(tile.toggleOn ?? {}) }, field, value as never);
    return { ...tile, toggleOn: on };
  }
  return setField(tile, field, value as never);
}

export function setSteps(tile: Tile, state: LookTarget, steps: readonly Step[]): Tile {
  if (state === "on") return { ...tile, toggleOn: withSteps({ ...(tile.toggleOn ?? {}) }, steps) };
  return withSteps(tile, steps);
}

// ---- Pages ----------------------------------------------------------------------------------------------------------

export function addPage(doc: LayoutDoc, name: string, afterIndex = doc.pages.length - 1): { doc: LayoutDoc; index: number } | null {
  if (doc.pages.length >= MAX_PAGES) return null;
  const page: Page = { pageId: newPageId(doc), name, tiles: [] };
  const pages = doc.pages.slice();
  pages.splice(afterIndex + 1, 0, page);
  return { doc: { ...doc, pages }, index: afterIndex + 1 };
}

export function duplicatePage(doc: LayoutDoc, index: number, name: string): { doc: LayoutDoc; index: number } | null {
  const page = doc.pages[index];
  if (!page || doc.pages.length >= MAX_PAGES) return null;
  const copy: Page = { ...cloneJson(page), pageId: newPageId(doc), name };
  const pages = doc.pages.slice();
  pages.splice(index + 1, 0, copy);
  return { doc: { ...doc, pages }, index: index + 1 };
}

export function updatePage(doc: LayoutDoc, index: number, change: (p: Page) => Page): LayoutDoc {
  const page = doc.pages[index];
  return page ? replacePage(doc, index, change(page)) : doc;
}

export function renamePage(doc: LayoutDoc, index: number, name: string): LayoutDoc {
  return updatePage(doc, index, (p) => setField(p, "name", name));
}

export function movePage(doc: LayoutDoc, from: number, to: number): LayoutDoc | null {
  if (from === to || from < 0 || to < 0 || from >= doc.pages.length || to >= doc.pages.length) return null;
  const pages = doc.pages.slice();
  const [p] = pages.splice(from, 1);
  pages.splice(to, 0, p!);
  return { ...doc, pages };
}

/** Folder tiles on other pages that open `pageId`. */
export function foldersTo(doc: LayoutDoc, pageId: string): number {
  let n = 0;
  for (const p of doc.pages) for (const t of p.tiles ?? []) if (t.targetPageId === pageId && p.pageId !== pageId) n++;
  return n;
}

/** Deletes a page. Folders that opened it become Back tiles; the start page moves to the first page if needed. */
export function deletePage(doc: LayoutDoc, index: number): LayoutDoc | null {
  const page = doc.pages[index];
  if (!page || doc.pages.length <= 1) return null;
  const id = page.pageId ?? "";
  const pages = doc.pages
    .filter((_, i) => i !== index)
    .map((p) =>
      (p.tiles ?? []).some((t) => t.targetPageId === id)
        ? withTiles(p, (p.tiles ?? []).map((t) => (t.targetPageId === id ? setField(t, "targetPageId", "") : t)))
        : p,
    );
  let next: LayoutDoc = { ...doc, pages };
  if (doc.startPageId === id || (!doc.startPageId && index === 0)) next = { ...next, startPageId: pages[0]?.pageId ?? "" };
  return next;
}

export function setStartPage(doc: LayoutDoc, pageId: string): LayoutDoc {
  return findPage(doc, pageId) < 0 ? doc : { ...doc, startPageId: pageId };
}

/** Sets the grid (0,0 = the deck chooses). Tiles that no longer fit move to free cells in reading order. */
export function setPageGrid(doc: LayoutDoc, index: number, cols: number, rows: number, effective: Grid, ordered: boolean): LayoutDoc | null {
  const page = doc.pages[index];
  if (!page) return null;
  let next: Page = setField(setField(page, "cols", cols), "rows", rows);
  if (ordered) return replacePage(doc, index, reflowOrdered(next, effective));
  const tiles = tilesOf(next);
  const keep: Place[] = [];
  const out: Tile[] = tiles.slice();
  const misfits: number[] = [];
  tiles.forEach((t, i) => {
    const p = placeOf(t);
    if (fits(p, effective) && !keep.some((k) => overlaps(k, p))) keep.push(p);
    else misfits.push(i);
  });
  for (const i of misfits) {
    const t = tiles[i]!;
    const p = placeOf(t);
    let spot = freeCell({ tiles: [] }, effective, Math.min(p.colSpan, effective.cols), Math.min(p.rowSpan, effective.rows), keep);
    if (!spot) spot = freeCell({ tiles: [] }, effective, 1, 1, keep);
    if (!spot) return null;
    keep.push(spot);
    out[i] = withPlace(t, spot);
  }
  next = withTiles(next, out);
  return replacePage(doc, index, next);
}

export function setPageMode(doc: LayoutDoc, index: number, mode: Mode | null, effective: Grid, ordered: boolean): LayoutDoc {
  const page = doc.pages[index];
  if (!page) return doc;
  let next = setField(page, "mode", modeValue(mode));
  if (ordered) next = reflowOrdered(next, effective);
  return replacePage(doc, index, next);
}

export { uniqueId };
