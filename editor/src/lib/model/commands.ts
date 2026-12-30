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
import {
  KIND,
  PAGE_TRANSITIONS,
  SWIPE_ACT,
  SWIPE_ACTIONS,
  SWIPE_DIR,
  SWIPE_DIRECTIONS,
  TRANSITION_NUM,
  type LayoutDoc,
  type Page,
  type SwipeActionName,
  type SwipeBinding,
  type SwipeDirName,
  type Tile,
  type ToggleOn,
  type TransitionName,
  enumNumber,
} from "./types";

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
 * Where the tiles under `to` go when a tile lands there: first into the place that tile leaves (so two of a size swap),
 * else to the nearest free cells. The others stay. Null when one of them finds no room, or `to` is outside the grid.
 */
export function makeWay(page: Page, grid: Grid, to: Place, keyId?: string): Map<string, Place> | null {
  if (!fits(to, grid)) return null;
  const self = tilesOf(page).find((t) => t.keyId !== undefined && t.keyId === keyId);
  const from = self ? placeOf(self) : null;
  const others = tilesOf(page).filter((t) => t !== self);
  const covered = others.filter((t) => overlaps(placeOf(t), to));
  const staying = others.filter((t) => !covered.includes(t)).map(placeOf);
  const area = (p: Place) => p.colSpan * p.rowSpan;
  covered.sort((a, b) => area(placeOf(b)) - area(placeOf(a)));
  for (const useLeft of from ? [true, false] : [false]) {
    const out = new Map<string, Place>();
    const taken = [to, ...staying];
    for (const tile of covered) {
      const p = placeOf(tile);
      let best: Place | null = null;
      let bestScore = Infinity;
      for (let row = 0; row + p.rowSpan <= grid.rows; row++)
        for (let col = 0; col + p.colSpan <= grid.cols; col++) {
          const spot = { ...p, col, row };
          if (taken.some((q) => overlaps(q, spot))) continue;
          let score = (col - p.col) ** 2 + (row - p.row) ** 2;
          const inLeft = from && col >= from.col && row >= from.row && col + p.colSpan <= from.col + from.colSpan && row + p.rowSpan <= from.row + from.rowSpan;
          if (useLeft && from && inLeft) score = (col - p.col - from.col + to.col) ** 2 + (row - p.row - from.row + to.row) ** 2 - 1000;
          if (score < bestScore) (bestScore = score), (best = spot);
        }
      if (!best) break;
      taken.push(best);
      out.set(tile.keyId ?? "", best);
    }
    if (out.size === covered.length) return out;
  }
  return null;
}

function withPlaces(page: Page, places: ReadonlyMap<string, Place>): Page {
  if (!places.size) return page;
  return withTiles(page, tilesOf(page).map((t) => (places.has(t.keyId ?? "") ? withPlace(t, places.get(t.keyId ?? "")!) : t)));
}

/** Puts a tile at `to`; the tiles there make way. Null when they cannot, or nothing would change. */
function placeTile(doc: LayoutDoc, pageIndex: number, keyId: string, to: Place, grid: Grid): LayoutDoc | null {
  const page = doc.pages[pageIndex];
  const tile = page && tilesOf(page).find((t) => t.keyId === keyId);
  if (!page || !tile) return null;
  const from = placeOf(tile);
  if (from.col === to.col && from.row === to.row && from.colSpan === to.colSpan && from.rowSpan === to.rowSpan) return null;
  const ways = makeWay(page, grid, to, keyId);
  return ways && replacePage(doc, pageIndex, withPlaces(page, new Map([...ways, [keyId, to]])));
}

/** Moves a tile to `col,row` on a grid page; the tiles there make way. */
export function moveTile(doc: LayoutDoc, pageIndex: number, keyId: string, col: number, row: number, grid: Grid): LayoutDoc | null {
  const tile = doc.pages[pageIndex]?.tiles?.find((t) => t.keyId === keyId);
  return tile ? placeTile(doc, pageIndex, keyId, { ...placeOf(tile), col, row }, grid) : null;
}

export function resizeTile(doc: LayoutDoc, pageIndex: number, keyId: string, colSpan: number, rowSpan: number, grid: Grid): LayoutDoc | null {
  const tile = doc.pages[pageIndex]?.tiles?.find((t) => t.keyId === keyId);
  if (!tile || colSpan < 1 || colSpan > 2 || rowSpan < 1 || rowSpan > 2) return null;
  return placeTile(doc, pageIndex, keyId, { ...placeOf(tile), colSpan, rowSpan }, grid);
}

/** Where a tile from elsewhere lands: a cell of a grid page, a position in the list of an ordered one, or any room. */
export type Landing = { col: number; row: number } | { index: number } | undefined;

/** Adds `template` to a page at `at`; the tiles there make way. */
export function insertTile(
  doc: LayoutDoc, pageIndex: number, grid: Grid, ordered: boolean, template: Tile, at?: Landing,
): { doc: LayoutDoc; keyId: string } | null {
  const page = doc.pages[pageIndex];
  if (!page) return null;
  if (at && "col" in at && !ordered) {
    const to = { ...placeOf(template), col: at.col, row: at.row };
    const ways = makeWay(page, grid, to);
    return ways && addTile(replacePage(doc, pageIndex, withPlaces(page, ways)), pageIndex, grid, false, to, template);
  }
  const added = addTile(doc, pageIndex, grid, ordered, undefined, template);
  if (!added || !ordered || !at || !("index" in at)) return added;
  return { ...added, doc: reorderTile(added.doc, pageIndex, added.keyId, at.index, grid) ?? added.doc };
}

/** Moves a tile to another page. Its id changes when that page has it already. A folder does not go into its own page. */
export function moveToPage(
  doc: LayoutDoc, from: { page: number; keyId: string; grid: Grid; ordered: boolean }, to: { page: number; grid: Grid; ordered: boolean; at?: Landing },
): { doc: LayoutDoc; keyId: string } | null {
  const tile = doc.pages[from.page]?.tiles?.find((t) => t.keyId === from.keyId);
  const target = doc.pages[to.page];
  if (!tile || !target || from.page === to.page || (tile.targetPageId && tile.targetPageId === target.pageId)) return null;
  const added = insertTile(doc, to.page, to.grid, to.ordered, tile, to.at);
  return added && { ...added, doc: deleteTile(added.doc, from.page, from.keyId, from.grid, from.ordered) };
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

export type ActionKind = "none" | "keys" | "host" | "folder" | "back" | "toggle" | "widget" | "encoder";

export function actionKind(tile: Tile): ActionKind {
  switch (tileKind(tile)) {
    case KIND.hid:
      return (tile.hidActions ?? []).length ? "keys" : "none";
    case KIND.host:
      return "host";
    case KIND.folder:
      return tile.targetPageId ? "folder" : "back";
    case KIND.toggle:
      return "toggle";
    case KIND.widget:
      return "widget";
    case KIND.encoder:
      return "encoder";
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
  if (kind === "host" || kind === "folder" || kind === "back" || kind === "none" || kind === "widget" || kind === "encoder") {
    delete t.hidActions;
    delete t.delaysMs;
  }
  switch (kind) {
    case "none":
      return setField(t, "kind", kindValue(KIND.hid));
    case "keys":
      t = setField(t, "kind", kindValue(KIND.hid));
      return t.hidActions?.length ? t : withSteps(t, [{ action: { hotkey: {} }, delayMs: 0 }]);
    case "host":
      return setField(t, "kind", kindValue(KIND.host));
    case "folder":
      t = setField(t, "kind", kindValue(KIND.folder));
      return setField(t, "targetPageId", firstOtherPage);
    case "back":
      return setField(t, "kind", kindValue(KIND.folder));
    case "toggle":
      t = setField(t, "kind", kindValue(KIND.toggle));
      if (!t.toggleOn) t = { ...t, toggleOn: { label: t.label ?? "" } };
      return { ...t, toggleOn: cleanToggle(t.toggleOn ?? {}) };
    case "widget":
      return setField(t, "kind", kindValue(KIND.widget));
    case "encoder":
      return setField(t, "kind", kindValue(KIND.encoder));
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

/** Deletes a page. Folders that opened it become Back tiles; open-page swipes targeting it reset to default. */
export function deletePage(doc: LayoutDoc, index: number): LayoutDoc | null {
  const page = doc.pages[index];
  if (!page || doc.pages.length <= 1) return null;
  const id = page.pageId ?? "";
  const pages = doc.pages
    .filter((_, i) => i !== index)
    .map((p) => {
      let next = p;
      if ((p.tiles ?? []).some((t) => t.targetPageId === id)) {
        next = withTiles(next, (next.tiles ?? []).map((t) => (t.targetPageId === id ? setField(t, "targetPageId", "") : t)));
      }
      if ((next.swipes ?? []).some((s) => s.targetPageId === id)) {
        const swipes = (next.swipes ?? []).filter((s) => s.targetPageId !== id);
        next = swipes.length ? { ...next, swipes } : setField(next, "swipes", undefined);
      }
      return next;
    });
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

// ---- Swipes ---------------------------------------------------------------------------------------------------------

export const SWIPE_DIRS: readonly SwipeDirName[] = ["left", "right", "up", "down"];

export function swipeDirValue(dir: SwipeDirName): string {
  return SWIPE_DIRECTIONS[SWIPE_DIR[dir]]!;
}

export function swipeActionValue(action: SwipeActionName): string {
  return SWIPE_ACTIONS[SWIPE_ACT[action]]!;
}

export function swipeActionName(binding: SwipeBinding | undefined): SwipeActionName {
  if (!binding) return "default";
  const n = enumNumber(binding.action, SWIPE_ACTIONS);
  const names: SwipeActionName[] = ["default", "none", "next_page", "prev_page", "back", "open_page", "hid"];
  return names[n] ?? "default";
}

export function swipeBindingOf(page: Page, dir: SwipeDirName): SwipeBinding | undefined {
  const want = SWIPE_DIR[dir];
  return (page.swipes ?? []).find((s) => enumNumber(s.direction, SWIPE_DIRECTIONS) === want);
}

export function swipeStepsOf(binding: SwipeBinding | undefined): Step[] {
  const actions = binding?.hidActions ?? [];
  const delays = binding?.delaysMs ?? [];
  return actions.map((action, i) => ({ action, delayMs: delays[i] ?? 0 }));
}

export function withSwipeSteps(binding: SwipeBinding, steps: readonly Step[]): SwipeBinding {
  const hidActions = steps.map((s) => s.action);
  const delays = steps.map((s) => Math.max(0, Math.round(s.delayMs)));
  const hasDelays = delays.some((d) => d > 0);
  let next: SwipeBinding = { ...binding };
  next = setField(next, "hidActions", hidActions.length ? hidActions : undefined);
  next = setField(next, "delaysMs", hasDelays ? delays : undefined);
  return next;
}

/** Updates, sets, or clears (null = default) a swipe binding on one page. */
export function setPageSwipe(doc: LayoutDoc, pageIndex: number, dir: SwipeDirName, binding: SwipeBinding | null): LayoutDoc {
  const page = doc.pages[pageIndex];
  if (!page) return doc;
  const want = SWIPE_DIR[dir];
  const rest = (page.swipes ?? []).filter((s) => enumNumber(s.direction, SWIPE_DIRECTIONS) !== want);
  const list = binding ? [...rest, { ...binding, direction: swipeDirValue(dir) }] : rest;
  const next = setField(page, "swipes", list.length ? list : undefined);
  return replacePage(doc, pageIndex, next);
}

/** Copies the swipes of `fromPageIndex` to every page in the layout. */
export function applySwipesToAllPages(doc: LayoutDoc, fromPageIndex: number): LayoutDoc {
  const src = doc.pages[fromPageIndex];
  if (!src) return doc;
  const template = src.swipes ?? [];
  const pages = doc.pages.map((p, i) => {
    if (i === fromPageIndex) return p;
    const copied = template
      .map((s) => cloneJson(s))
      .filter((s) => !(enumNumber(s.action, SWIPE_ACTIONS) === SWIPE_ACT.open_page && s.targetPageId === p.pageId));
    return setField(p, "swipes", copied.length ? copied : undefined);
  });
  return { ...doc, pages };
}

// ---- Appearance (wallpaper & page transition) -----------------------------------------------------------------------

export const TRANSITION_NAMES: readonly TransitionName[] = ["slide", "fade", "zoom", "none"];

export function transitionName(doc: LayoutDoc | null | undefined): TransitionName {
  if (!doc) return "slide";
  const n = enumNumber(doc.transition, PAGE_TRANSITIONS);
  switch (n) {
    case TRANSITION_NUM.fade:
      return "fade";
    case TRANSITION_NUM.zoom:
      return "zoom";
    case TRANSITION_NUM.none:
      return "none";
    default:
      return "slide";
  }
}

export function transitionValue(name: TransitionName): string {
  return PAGE_TRANSITIONS[TRANSITION_NUM[name]]!;
}

export function setWallpaper(doc: LayoutDoc, wallpaper: string): LayoutDoc {
  if ((doc.wallpaper ?? "") === wallpaper) return doc;
  return setField(doc, "wallpaper", wallpaper);
}

export function setTransition(doc: LayoutDoc, name: TransitionName): LayoutDoc {
  const val = transitionValue(name);
  if (transitionName(doc) === name && doc.transition === val) return doc;
  return setField(doc, "transition", val);
}

export { uniqueId };
