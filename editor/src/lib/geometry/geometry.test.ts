// The preview's geometry against the deck's own: tests/ui-geometry holds what the simulator measured with
// firmware/src/ui/deck_ui.c for every case layout on the three Tier 1 boards.
import { describe, expect, test } from "vitest";
import { decodeIcon } from "../icons/dpi";
import { repoDir, repoFile } from "../test-files";
import { pageMode, placeOf } from "../model/doc";
import type { Page, Tile } from "../model/types";
import { SYMBOL_FONT, symbolWidth } from "../icons/symbols";
import { type Link, type Rect, layoutPage, tileContent } from "./layout";
import { type Rotation, type Screen, turned } from "./screen";

const goldens = import.meta.glob<Golden>("../../../../tests/ui-geometry/*.json", { eager: true, import: "default" });
const files = Object.keys(goldens).sort();

interface Golden {
  board: { id: string; width: number; height: number; shape: string; screenClass: Screen["screenClass"] };
  layout: { pages: Page[]; rotation?: Rotation };
  pages: Array<{
    pageId: string;
    mode: string;
    cols?: number;
    rows?: number;
    ringPage?: number;
    ringPages?: number;
    ringCentre?: Rect;
    statusBar: { rect: Rect; title: Rect; icons: Rect } | null;
    tiles: Array<{ keyId: string; rect: Rect; shape: string; icon: Rect | null; label: { rect: Rect; lines: number } | null }>;
    hidden: string[];
  }>;
}

const MODE = { grid: "PAGE_MODE_GRID", ring: "PAGE_MODE_RING", carousel: "PAGE_MODE_CAROUSEL", single: "PAGE_MODE_SINGLE_WIDGET" };
const ALL_LINKS: Link[] = ["usb", "bluetooth", "wifi"];
const add = (a: Rect, x: number, y: number): Rect => ({ x: a.x + x, y: a.y + y, w: a.w, h: a.h });

/** Own size of an uploaded icon the simulator had, or null. */
function pictureOf(iconId: string | undefined) {
  const name = `${iconId}.dpi`;
  if (!repoDir("tests/icons/good").includes(name)) return null;
  const image = decodeIcon(new Uint8Array(repoFile(`tests/icons/good/${name}`)));
  if (typeof image === "string") throw new Error(image);
  return { w: image.width, h: image.height, picture: true };
}

test("golden files are there", () => {
  expect(files.length).toBeGreaterThanOrEqual(21);
});

describe.each(files)("%s", (file) => {
  const golden = goldens[file]!;
  const b = golden.board;
  const native: Screen = { width: b.width, height: b.height, round: b.shape === "round", screenClass: b.screenClass };
  const screen = turned(native, golden.layout.rotation ?? 0);
  test.each(golden.pages.map((p) => [`${p.pageId}${p.ringPage ? `#${p.ringPage}` : ""}`, p] as const))("%s", (_, expected) => {
    const page = golden.layout.pages.find((p) => p.pageId === expected.pageId)!;
    const tiles: Tile[] = page.tiles ?? [];
    const geo = layoutPage(
      screen,
      { mode: pageMode(page), cols: page.cols ?? 0, rows: page.rows ?? 0, tiles: tiles.map(placeOf) },
      { ringPage: expected.ringPage ?? 0, links: ALL_LINKS },
    );
    expect(MODE[geo.mode]).toBe(expected.mode);
    if (expected.mode === "PAGE_MODE_GRID") expect([geo.grid?.cols, geo.grid?.rows]).toEqual([expected.cols, expected.rows]);
    if (expected.ringPages) expect(geo.ring?.rings).toBe(expected.ringPages);
    if (expected.ringCentre) expect(geo.ring?.centre).toEqual(expected.ringCentre);
    expect(geo.statusBar ?? null).toEqual(expected.statusBar);
    expect(geo.hidden.map((i) => tiles[i]!.keyId)).toEqual(expected.hidden);
    const shown = geo.tiles.map((box) => {
      const t = tiles[box.index]!;
      const sw = symbolWidth(t.iconId, screen.screenClass);
      const c = tileContent(screen, box, {
        label: t.label ?? "",
        icon: sw ? { w: sw, h: SYMBOL_FONT[screen.screenClass].line } : pictureOf(t.iconId),
        ownBg: !!t.bgColor,
      });
      return {
        keyId: t.keyId,
        rect: { x: box.x, y: box.y, w: box.w, h: box.h },
        shape: box.circle ? "circle" : "rect",
        icon: c.icon ? add(c.icon, box.x, box.y) : null,
        label: c.label ? { rect: add(c.label, box.x, box.y), lines: c.label.h / c.font.lineHeight } : null,
      };
    });
    expect(shown).toEqual(expected.tiles);
  });
});
