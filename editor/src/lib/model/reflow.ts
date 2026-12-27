// "Copy from another deck": the pages of one deck, re-flowed for another screen. Tiles keep their reading order and
// size; what does not fit goes onto extra pages ("Name 2"), and folders keep pointing at the right page.
import { type Rotation, type Screen, autoGrid, autoMode, pageGrid, turned } from "../geometry/screen";
import { type Grid, overlaps } from "./commands";
import { MAX_PAGES, MAX_TEXT_BYTES, MAX_TILES, cloneJson, cutToBytes, pageMode, placeOf, rotationOf, setField, startPageId, uniqueId, withPlace } from "./doc";
import type { LayoutDoc, Page, Tile } from "./types";

export interface ReflowResult {
  doc: LayoutDoc;
  /** Pages added because tiles did not fit. */
  extraPages: number;
  /** Pages left out because the layout would have more than 32. */
  droppedPages: number;
  /** Where each source page went (the first of its pages); pages left out are missing. */
  pageIds: ReadonlyMap<string, string>;
  /** Where each tile went, "page/key" to "page/key"; tiles left out are missing. */
  tileKeys: ReadonlyMap<string, string>;
}

function readingOrder(tiles: readonly Tile[]): Tile[] {
  return tiles
    .map((t, i) => ({ t, i, p: placeOf(t) }))
    .sort((a, b) => a.p.row - b.p.row || a.p.col - b.p.col || a.i - b.i)
    .map((x) => x.t);
}

/** Splits tiles into pages of `grid`, keeping order and size (2-cell tiles shrink only if they never fit). */
function pack(tiles: readonly Tile[], grid: Grid, ordered: boolean): Tile[][] {
  const pages: Tile[][] = [];
  let current: Tile[] = [];
  let taken: ReturnType<typeof placeOf>[] = [];
  const capacity = MAX_TILES;
  const place = (cs: number, rs: number) => {
    for (let row = 0; row + rs <= grid.rows; row++)
      for (let col = 0; col + cs <= grid.cols; col++) {
        const c = { col, row, colSpan: cs, rowSpan: rs };
        if (!taken.some((o) => overlaps(o, c))) return c;
      }
    return null;
  };
  for (const t of tiles) {
    const p = placeOf(t);
    const cs = ordered ? 1 : Math.min(p.colSpan, grid.cols);
    const rs = ordered ? 1 : Math.min(p.rowSpan, grid.rows);
    let spot = current.length < capacity ? place(cs, rs) : null;
    if (!spot) {
      if (current.length) pages.push(current);
      current = [];
      taken = [];
      spot = place(cs, rs)!;
    }
    taken.push(spot);
    current.push(withPlace(t, spot));
  }
  if (current.length || !pages.length) pages.push(current);
  return pages;
}

const MIN_CELL_PX = 80;

/** Pages with a finer grid of their own whose tiles do not fit into the target's: they keep it if its keys stay large enough. */
export function ownGrids(source: LayoutDoc, target: Screen): Map<string, Grid> {
  const grids = new Map<string, Grid>();
  if (autoMode(target) !== "grid") return grids;
  for (const page of source.pages) {
    if (!page.cols || !page.rows || (pageMode(page) ?? "grid") !== "grid") continue;
    const own = pageGrid(target, page.cols, page.rows);
    if (target.width / own.cols < MIN_CELL_PX || target.height / own.rows < MIN_CELL_PX) continue;
    if (pack(readingOrder(page.tiles ?? []), autoGrid(target), false).length > 1) grids.set(page.pageId ?? "", own);
  }
  return grids;
}

/**
 * The source layout's pages, laid out for `target`. The result keeps `keepIds`' layoutId and revision (the app owns
 * them) and only the fields the contract knows at the top level. Pages in `grids` get that grid instead of the deck's own.
 */
export function reflowLayout(source: LayoutDoc, target: Screen, keepIds: { layoutId?: string; revision?: number }, pageName: (name: string, n: number) => string, grids?: ReadonlyMap<string, Grid>): ReflowResult {
  const grid = autoGrid(target);
  const ordered = autoMode(target) !== "grid";
  const taken = new Set<string>();
  const firstOf = new Map<string, string>();
  const tileKeys = new Map<string, string>();
  const out: Page[] = [];
  let extraPages = 0;
  let wanted = 0;

  // First pass: ids of the first piece of each page (folders point there).
  for (const page of source.pages) {
    const id = uniqueId(page.pageId || "page", taken);
    taken.add(id);
    firstOf.set(page.pageId ?? "", id);
  }

  for (const page of source.pages) {
    const tiles = readingOrder(page.tiles ?? []);
    // Ring and carousel pages show tiles in order; with the grid left to the deck positions are checked against 8 x 8.
    const own = ordered ? undefined : grids?.get(page.pageId ?? "");
    const g = own ?? (ordered ? { cols: tiles.length <= grid.cols * 8 ? grid.cols : 8, rows: 8 } : grid);
    const pieces = pack(tiles, g, ordered);
    wanted += pieces.length;
    pieces.forEach((tiles, n) => {
      if (out.length >= MAX_PAGES) return;
      let id = firstOf.get(page.pageId ?? "")!;
      if (n > 0) {
        id = uniqueId(`${id}`.slice(0, 20) + `-${n + 1}`, taken);
        taken.add(id);
        extraPages++;
      }
      // Grid and mode are otherwise left to the target deck.
      let p: Page = cloneJson(page);
      // A page of one widget over the whole screen, such as the calendar, stays one on any deck.
      const single = pageMode(page) === "single" && page.tiles?.length === 1;
      p = setField(p, "mode", single ? page.mode : undefined);
      p = setField(p, "cols", own?.cols);
      p = setField(p, "rows", own?.rows);
      p.pageId = id;
      // A page that takes no swipes would keep its second part out of reach.
      if (pieces.length > 1) p = setField(p, "swipes", undefined);
      if (n > 0) p.name = cutToBytes(pageName(page.name ?? "", n + 1), MAX_TEXT_BYTES);
      p.tiles = tiles.map((t) => {
        const c = cloneJson(t);
        if (t.keyId) tileKeys.set(`${page.pageId ?? ""}/${t.keyId}`, `${id}/${t.keyId}`);
        if (typeof c.targetPageId === "string" && c.targetPageId) {
          const mapped = firstOf.get(c.targetPageId);
          if (mapped) c.targetPageId = mapped;
        }
        return c;
      });
      out.push(p);
    });
  }

  // Folders to pages that were left out lead nowhere; make them "back".
  const ids = new Set(out.map((p) => p.pageId));
  for (const p of out)
    p.tiles = (p.tiles ?? []).map((t) => (t.targetPageId && !ids.has(t.targetPageId) ? setField(t, "targetPageId", undefined) : t));

  const start = firstOf.get(startPageId(source)) ?? out[0]?.pageId ?? "";
  const doc: LayoutDoc = { format: source.format, pages: out, startPageId: ids.has(start) ? start : (out[0]?.pageId ?? "") };
  if (keepIds.layoutId !== undefined) doc.layoutId = keepIds.layoutId;
  if (keepIds.revision !== undefined) doc.revision = keepIds.revision;
  if (source.wallpaper) doc.wallpaper = source.wallpaper;
  if (source.transition) doc.transition = source.transition;
  const pageIds = new Map([...firstOf].filter(([, id]) => ids.has(id)));
  return { doc, extraPages, droppedPages: Math.max(0, wanted - out.length), pageIds, tileKeys };
}

/**
 * The layout for the deck turned to `rotation`. Between upright and sideways every grid page swaps columns and rows.
 * Tiles stay where they are if all of them still fit, else they are laid out again in reading order; if that needs more
 * room, rows become columns, which always fits. `native` is the deck's screen as built.
 */
export function turnLayout(doc: LayoutDoc, native: Screen, rotation: Rotation): LayoutDoc {
  if ((rotationOf(doc) - rotation) % 180 === 0) return { ...doc, rotation };
  const screen = turned(native, rotation);
  const pages = doc.pages.map((page) => {
    if ((pageMode(page) ?? autoMode(screen)) !== "grid") return page;
    const next: Page = page.cols || page.rows ? { ...page, cols: page.rows, rows: page.cols } : { ...page };
    const grid = pageGrid(screen, next.cols ?? 0, next.rows ?? 0);
    const tiles = page.tiles ?? [];
    const fits = tiles.map(placeOf).every((p) => p.col + p.colSpan <= grid.cols && p.row + p.rowSpan <= grid.rows);
    if (fits) return next;
    const packed = pack(readingOrder(tiles), grid, false);
    next.tiles =
      packed.length === 1
        ? packed[0]!
        : tiles.map((t) => {
            const p = placeOf(t);
            return withPlace(t, { col: p.row, row: p.col, colSpan: p.rowSpan, rowSpan: p.colSpan });
          });
    return next;
  });
  return { ...doc, rotation, pages };
}
