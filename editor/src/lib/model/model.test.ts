import { describe, expect, test } from "vitest";
import { repoFile, repoText } from "../test-files";
import { type Screen, turned } from "../geometry/screen";
import {
  actionKind, addPage, addTile, deletePage, deleteTile, foldersTo, insertTile, makeWay, moveTile, moveToPage, movePage, reflowOrdered,
  reorderTile, resizeTile, setActionKind, setLook, setPageGrid, setSteps,
} from "./commands";
import { cutToBytes, emptyDocument, isEditable, placeOf, rotationOf, stepsOf, utf8Bytes } from "./doc";
import { MAX_ENVELOPE_BYTES, layoutPageEnvelopeSize } from "./protoSize";
import type { HostActionsConfig } from "../bridge/types";
import { copyActions } from "./copy-actions";
import { ownGrids, reflowLayout, turnLayout } from "./reflow";
import type { LayoutDoc, Page, Tile } from "./types";
import { hasErrors, validate } from "./validate";

const SEVEN: Screen = { width: 1024, height: 600, round: false, screenClass: "large" };
const ROUND: Screen = { width: 240, height: 240, round: true, screenClass: "small" };
const GRID = { cols: 5, rows: 3 };

const tile = (keyId: string, col: number, row: number, extra: Partial<Tile> = {}): Tile => ({ keyId, col, row, kind: "TILE_KIND_HID", ...extra });
const doc = (...pages: Page[]): LayoutDoc => ({ format: 1, layoutId: "L", revision: 3, startPageId: pages[0]?.pageId, pages });
const keys = (d: LayoutDoc | null, i = 0) => (d?.pages[i]?.tiles ?? []).map((t) => `${t.keyId}@${placeOf(t).col},${placeOf(t).row}`);

describe("text limits are bytes", () => {
  test("utf8", () => {
    expect(utf8Bytes("abc")).toBe(3);
    expect(utf8Bytes("Grüße")).toBe(7);
    expect(utf8Bytes("👋")).toBe(4);
  });
  test("cut never splits a character", () => {
    expect(cutToBytes("aaaa👋", 6)).toBe("aaaa");
    expect(cutToBytes("Привіт", 5)).toBe("Пр");
  });
});

describe("tiles", () => {
  const d = doc({ pageId: "p", tiles: [tile("a", 0, 0), tile("b", 1, 0), tile("c", 0, 1, { colSpan: 2 })] });

  test("add goes to the first free cell", () => {
    const r = addTile(d, 0, GRID, false)!;
    expect(r.keyId).toBe("t1");
    expect(keys(r.doc)).toContain("t1@2,0");
  });
  test("move to a free cell, swap with an equal tile, stay inside the grid", () => {
    expect(keys(moveTile(d, 0, "a", 4, 2, GRID))).toContain("a@4,2");
    expect(keys(moveTile(d, 0, "a", 1, 0, GRID))).toEqual(["a@1,0", "b@0,0", "c@0,1"]);
    expect(moveTile(d, 0, "c", 4, 1, GRID)).toBeNull();
    expect(moveTile(d, 0, "a", 0, 0, GRID)).toBeNull();
  });
  test("tiles of another size make way by the shortest path; the rest stay", () => {
    expect(keys(moveTile(d, 0, "a", 1, 1, GRID))).toEqual(["a@1,1", "b@1,0", "c@0,2"]);
    expect(keys(moveTile(d, 0, "c", 0, 0, GRID))).toEqual(["a@0,1", "b@1,1", "c@0,0"]);
    expect(keys(resizeTile(d, 0, "a", 1, 2, GRID))).toEqual(["a@0,0", "b@1,0", "c@1,1"]);
    expect(resizeTile(d, 0, "a", 3, 1, GRID)).toBeNull();
  });
  test("no room to make way: nothing moves", () => {
    const full = { tiles: [tile("a", 0, 0), tile("b", 1, 0), tile("c", 0, 1, { colSpan: 2 })] };
    expect(makeWay(full, { cols: 2, rows: 2 }, { col: 0, row: 1, colSpan: 1, rowSpan: 1 }, "a")).toBeNull();
    expect(makeWay(full, { cols: 2, rows: 2 }, { col: 1, row: 0, colSpan: 1, rowSpan: 1 })).toBeNull();
  });
  test("a move never loses a tile or puts two on one cell", () => {
    let seed = 7;
    const rnd = (n: number) => (seed = (seed * 48271) % 2147483647) % n;
    let page = doc({ pageId: "p", tiles: [] });
    for (let i = 0; i < 9; i++) page = addTile(page, 0, GRID, false, undefined, tile("t", 0, 0, i % 4 ? {} : { colSpan: 2, rowSpan: i % 8 ? 1 : 2 }))?.doc ?? page;
    const n = page.pages[0]!.tiles!.length;
    for (let i = 0; i < 400; i++) {
      page = moveTile(page, 0, page.pages[0]!.tiles![rnd(n)]!.keyId!, rnd(5), rnd(3), GRID) ?? page;
      const cells = page.pages[0]!.tiles!.flatMap((t) => {
        const p = placeOf(t);
        return Array.from({ length: p.colSpan * p.rowSpan }, (_, k) => `${p.col + (k % p.colSpan)},${p.row + Math.floor(k / p.colSpan)}`);
      });
      expect(new Set(cells).size).toBe(cells.length);
      expect(page.pages[0]!.tiles!.length).toBe(n);
    }
  });
  test("a tile from elsewhere lands where it is dropped, and gets a new id when needed", () => {
    const r = insertTile(d, 0, GRID, false, tile("a", 3, 2), { col: 1, row: 0 })!;
    expect(r.keyId).toBe("t1");
    expect(keys(r.doc)).toContain("t1@1,0");
    expect(keys(r.doc)).toContain("b@2,0");
    const ring = doc({ pageId: "r", tiles: [tile("a", 0, 0), tile("b", 1, 0)] });
    expect(insertTile(ring, 0, GRID, true, tile("x", 0, 0), { index: 1 })!.doc.pages[0]!.tiles!.map((t) => t.keyId)).toEqual(["a", "x", "b"]);
  });
  test("to another page, but no folder into itself", () => {
    const two = doc(d.pages[0]!, { pageId: "q", tiles: [tile("a", 0, 0)] });
    const from = { page: 0, keyId: "a", grid: GRID, ordered: false };
    const r = moveToPage(two, from, { page: 1, grid: GRID, ordered: false })!;
    expect(keys(r.doc)).toEqual(["b@1,0", "c@0,1"]);
    expect(keys(r.doc, 1)).toEqual(["a@0,0", "t1@1,0"]);
    const folder = doc({ pageId: "p", tiles: [tile("f", 0, 0, { kind: "TILE_KIND_FOLDER", targetPageId: "q" })] }, { pageId: "q", tiles: [] });
    expect(moveToPage(folder, { ...from, keyId: "f" }, { page: 1, grid: GRID, ordered: false })).toBeNull();
  });
  test("delete keeps the rest untouched", () => {
    expect(keys(deleteTile(d, 0, "b", GRID, false))).toEqual(["a@0,0", "c@0,1"]);
  });
  test("ordered pages keep list order on the grid", () => {
    const ring = doc({ pageId: "r", mode: "PAGE_MODE_RING", tiles: [tile("a", 0, 0), tile("b", 1, 0), tile("c", 2, 0)] });
    expect(keys(reorderTile(ring, 0, "c", 0, { cols: 3, rows: 2 }))).toEqual(["c@0,0", "a@1,0", "b@2,0"]);
    const many = { tiles: Array.from({ length: 20 }, (_, i) => tile(`k${i}`, 0, 0)) };
    const flowed = reflowOrdered(many, { cols: 3, rows: 2 });
    expect(new Set(flowed.tiles!.map((t) => `${t.col ?? 0},${t.row ?? 0}`)).size).toBe(20);
    expect(flowed.tiles!.every((t) => (t.row ?? 0) < 8 && (t.col ?? 0) < 8)).toBe(true);
  });
});

describe("actions", () => {
  test("switching kinds drops fields the new kind does not use", () => {
    const t = tile("a", 0, 0, { label: "Hi", hidActions: [{ text: "x" }] });
    const f = setActionKind(t, "folder", "p2");
    expect(f).toMatchObject({ kind: "TILE_KIND_FOLDER", targetPageId: "p2", label: "Hi" });
    expect(f.hidActions).toBeUndefined();
    expect(actionKind(setActionKind(f, "back"))).toBe("back");
    const g = setActionKind(t, "toggle");
    expect(g.toggleOn).toEqual({ label: "Hi" });
    expect(g.hidActions).toEqual([{ text: "x" }]);
  });
  test("sequences keep one delay per action, left out when all are 0", () => {
    const t = setSteps(tile("a", 0, 0), "off", [
      { action: { hotkey: { modifiers: 8, keycodes: [44] } }, delayMs: 200 },
      { action: { text: "hi" }, delayMs: 0 },
    ]);
    expect(t.delaysMs).toEqual([200, 0]);
    expect(setSteps(t, "off", [{ action: { text: "a" }, delayMs: 0 }]).delaysMs).toBeUndefined();
    expect(stepsOf(t)).toHaveLength(2);
    expect(setLook(t, "off", "bgColor", 0).bgColor).toBeUndefined();
    expect(setLook(t, "on", "label", "On").toggleOn).toEqual({ label: "On" });
  });
  test("unknown kinds and fields are not editable", () => {
    expect(isEditable(tile("a", 0, 0))).toBe(true);
    expect(isEditable(tile("a", 0, 0, { kind: "TILE_KIND_WIDGET" }))).toBe(true);
    expect(isEditable(tile("a", 0, 0, { kind: "TILE_KIND_ENCODER" }))).toBe(true);
    expect(isEditable(tile("a", 0, 0, { kind: 99 }))).toBe(false);
    expect(isEditable(tile("a", 0, 0, { future: 1 }))).toBe(false);
    expect(isEditable(tile("a", 0, 0, { hidActions: [{ mouse: {} }] }))).toBe(false);
  });
  test("an unknown tile survives other edits byte for byte", () => {
    const odd = { keyId: "w", kind: "TILE_KIND_WIDGET", widget: { type: "clock", tz: "UTC" }, col: 1 };
    const d = doc({ pageId: "p", tiles: [tile("a", 0, 0), odd as Tile] });
    const after = moveTile(addTile(d, 0, GRID, false)!.doc, 0, "a", 3, 2, GRID)!;
    expect(after.pages[0]!.tiles!.find((t) => t.keyId === "w")).toEqual(odd);
  });
});

describe("pages", () => {
  const d = doc(
    { pageId: "home", name: "Home", tiles: [tile("f", 0, 0, { kind: "TILE_KIND_FOLDER", targetPageId: "more" })] },
    { pageId: "more", name: "More", tiles: [] },
  );
  test("add, move", () => {
    const a = addPage(d, "Page 3")!;
    expect(a.doc.pages.map((p) => p.pageId)).toEqual(["home", "more", "page-3"]);
    expect(movePage(a.doc, 2, 0)!.pages[0]!.pageId).toBe("page-3");
  });
  test("delete turns folders into Back and keeps a start page", () => {
    expect(foldersTo(d, "more")).toBe(1);
    const x = deletePage(d, 1)!;
    expect(actionKind(x.pages[0]!.tiles![0]!)).toBe("back");
    const y = deletePage(d, 0)!;
    expect(y.startPageId).toBe("more");
    expect(deletePage(doc({ pageId: "only" }), 0)).toBeNull();
  });
  test("a smaller grid moves tiles that no longer fit", () => {
    const big = doc({ pageId: "p", cols: 5, rows: 3, tiles: [tile("a", 4, 2), tile("b", 0, 0)] });
    const small = setPageGrid(big, 0, 2, 2, { cols: 2, rows: 2 }, false)!;
    expect(keys(small)).toEqual(["a@1,0", "b@0,0"]);
    expect(setPageGrid(doc({ pageId: "p", tiles: [tile("a", 0, 0), tile("b", 1, 0)] }), 0, 1, 1, { cols: 1, rows: 1 }, false)).toBeNull();
  });
});

describe("validate", () => {
  test("a fresh document is fine", () => {
    expect(validate(emptyDocument("Home"), SEVEN)).toEqual([]);
  });
  test("finds what the app would refuse", () => {
    const bad = doc(
      { pageId: "a b", name: "x".repeat(48), cols: 3, rows: 0, tiles: [tile("t", 0, 0), tile("t", 0, 0, { colSpan: 3 })] },
      { pageId: "two", tiles: [tile("f", 9, 9, { kind: "TILE_KIND_FOLDER", targetPageId: "gone" }), tile("h", 0, 0, { hidActions: [{ hotkey: { keycodes: [4, 5, 6, 7, 8, 9, 10] } }] })] },
    );
    const found = new Set(validate(bad, SEVEN).map((i) => i.key));
    for (const k of ["page_id", "name_too_long", "grid_values", "tile_id_duplicate", "span", "outside_grid", "folder_target", "keycodes"])
      expect(found, k).toContain(`editor.problem.${k}`);
    expect(hasErrors(validate(bad, SEVEN))).toBe(true);
  });
  test("non-US text is a warning, not an error", () => {
    const d = doc({ pageId: "p", tiles: [tile("a", 0, 0, { hidActions: [{ text: "Grüße\n" }] })] });
    const issues = validate(d, SEVEN);
    expect(issues.map((i) => [i.level, i.key])).toEqual([["warning", "editor.warning.text_not_us"]]);
    expect(issues[0]!.params).toEqual({ chars: "ü ß" });
  });
  test("an automatic grid is checked against 8 x 8", () => {
    const d = doc({ pageId: "p", tiles: [tile("a", 7, 7)] });
    expect(validate(d, SEVEN).filter((i) => i.level === "error")).toEqual([]);
    expect(validate(doc({ pageId: "p", tiles: [tile("a", 8, 0)] }), SEVEN).map((i) => i.key)).toContain("editor.problem.outside_grid");
  });
  test("a page too large for one envelope", () => {
    const tiles = Array.from({ length: 64 }, (_, i) =>
      tile(`t${i}`, i % 8, Math.floor(i / 8), { label: "é".repeat(23), hidActions: Array.from({ length: 12 }, () => ({ text: "x".repeat(47) })) }),
    );
    expect(validate(doc({ pageId: "p", cols: 8, rows: 8, tiles }), SEVEN).map((i) => i.key)).toContain("editor.problem.page_too_large");
  });
});

describe("protobuf size matches the fixtures", () => {
  test.each(["layout_page_first", "layout_page_toggles"])("%s", (name) => {
    const json = JSON.parse(repoText(`tests/protocol-fixtures/json/${name}.json`)) as {
      seq?: number; ack?: number; layoutPage: { revision?: number; index?: number; page: Page };
    };
    const lp = json.layoutPage;
    const size = layoutPageEnvelopeSize(lp.page, lp.index ?? 0, { seq: json.seq ?? 0, ack: json.ack ?? 0, revision: lp.revision ?? 0 });
    expect(size).toBe(repoFile(`tests/protocol-fixtures/pb/${name}.pb`).length);
    expect(size).toBeLessThan(MAX_ENVELOPE_BYTES);
  });
});

describe("copy from another deck", () => {
  const src = doc(
    { pageId: "home", name: "Home", cols: 5, rows: 3, tiles: [
      ...Array.from({ length: 9 }, (_, i) => tile(`k${i}`, i % 5, Math.floor(i / 5))),
      tile("f", 4, 2, { kind: "TILE_KIND_FOLDER", targetPageId: "more" }),
      tile("big", 2, 2, { colSpan: 2 }),
    ] },
    { pageId: "more", name: "More", mode: "PAGE_MODE_GRID", tiles: [tile("x", 0, 0, { unknownField: true })] },
  );
  const name = (n: string, i: number) => `${n} ${i}`;

  test("keeps a page of one widget over the whole screen", () => {
    const month = { format: 1, pages: [{ pageId: "m", mode: "PAGE_MODE_SINGLE_WIDGET", tiles: [{ keyId: "a" }] }, { pageId: "r", mode: "PAGE_MODE_RING", tiles: [{ keyId: "b" }] }] } as LayoutDoc;
    const r = reflowLayout(month, { width: 1133, height: 744, round: false, screenClass: "large" }, {}, (n) => n);
    expect(r.doc.pages.map((p) => p.mode)).toEqual(["PAGE_MODE_SINGLE_WIDGET", undefined]);
  });

  test("onto a smaller grid: extra pages, folders still right, ids kept", () => {
    const small: Screen = { width: 400, height: 300, round: false, screenClass: "medium" }; // 3 x 2
    const r = reflowLayout(src, small, { layoutId: "T", revision: 7 }, name);
    expect(r.doc.layoutId).toBe("T");
    expect(r.doc.revision).toBe(7);
    expect(r.doc.pages.map((p) => p.pageId)).toEqual(["home", "home-2", "more"]);
    expect(r.doc.pages[1]!.name).toBe("Home 2");
    expect(r.extraPages).toBe(1);
    const all = r.doc.pages.flatMap((p) => p.tiles ?? []);
    expect(all.find((t) => t.keyId === "f")!.targetPageId).toBe("more");
    expect(all.find((t) => t.keyId === "x")).toMatchObject({ unknownField: true });
    expect(r.doc.pages.every((p) => p.cols === undefined && p.mode === undefined)).toBe(true);
    for (const p of r.doc.pages) expect(validate({ ...r.doc, pages: [p] }, small).filter((i) => i.level === "error" && i.key !== "editor.problem.start_page" && i.key !== "editor.problem.folder_target")).toEqual([]);
  });

  test("onto a round deck: one ring page holds them in order", () => {
    const r = reflowLayout(src, ROUND, {}, name);
    expect(r.doc.pages).toHaveLength(2);
    expect(r.doc.pages[0]!.tiles!.map((t) => t.keyId)).toEqual(["k0", "k1", "k2", "k3", "k4", "k5", "k6", "k7", "k8", "big", "f"]);
    expect(hasErrors(validate(r.doc, ROUND))).toBe(false);
    expect(r.doc.layoutId).toBeUndefined();
  });

  test("at most 32 pages", () => {
    const many = doc(...Array.from({ length: 32 }, (_, i) => ({ pageId: `p${i}`, tiles: Array.from({ length: 15 }, (_, k) => tile(`k${k}`, k % 5, Math.floor(k / 5))) })));
    const r = reflowLayout(many, { width: 400, height: 300, round: false, screenClass: "medium" }, {}, name);
    expect(r.doc.pages).toHaveLength(32);
    expect(r.droppedPages).toBeGreaterThan(0);
  });

  test("a page with a finer grid keeps it where the keys stay large enough, else both parts can be swiped to", () => {
    const swipes = [{ direction: "SWIPE_DIRECTION_LEFT", action: "SWIPE_ACTION_NONE" }] as Page["swipes"];
    const lamp = doc({ pageId: "lamp", name: "Lamp", cols: 5, rows: 4, swipes, tiles: Array.from({ length: 20 }, (_, i) => tile(`k${i}`, i % 5, Math.floor(i / 5))) }, { pageId: "few", cols: 5, rows: 4, tiles: [tile("a", 4, 3)] });
    const large = reflowLayout(lamp, SEVEN, {}, name, ownGrids(lamp, SEVEN));
    expect(large.doc.pages).toHaveLength(2);
    expect(large.doc.pages[0]).toMatchObject({ cols: 5, rows: 4, swipes });
    expect(large.doc.pages[1]!.cols).toBeUndefined();
    const small: Screen = { width: 400, height: 300, round: false, screenClass: "medium" };
    expect(ownGrids(lamp, small).size).toBe(0);
    const split = reflowLayout(lamp, small, {}, name, ownGrids(lamp, small));
    expect(split.doc.pages.length).toBeGreaterThan(2);
    expect(split.doc.pages.every((p) => p.swipes === undefined)).toBe(true);
  });

  test("what the keys do follows the tiles to their new pages", () => {
    const small: Screen = { width: 400, height: 300, round: false, screenClass: "medium" }; // 3 x 2
    const r = reflowLayout(src, small, {}, name);
    const split = r.doc.pages[1]!.tiles![0]!.keyId!;
    const config: HostActionsConfig = {
      format: 1,
      bindings: {
        "home/k0": { kind: "shell", command: "ls", switchPageId: "more" },
        [`home/${split}`]: { kind: "plugin", pluginId: "smart-home", actionId: "lamp_toggle", params: { deviceId: "L" } },
        "home/gone": { kind: "shell", command: "rm" },
        "more/x": { kind: "openUrl", url: "https://example.com", switchPageId: "nowhere" },
        "home/k1": { kind: "switchPage", pageId: "nowhere" },
        "home/k2": { kind: "multi", steps: [{ type: "switchPage", pageId: "nowhere" }, { type: "delay", ms: 10 }, { type: "switchPage", pageId: "home" }] },
      },
      appRules: [
        { id: "a", app: "com.apple.Safari", pageId: "more", enabled: true },
        { id: "b", app: "com.apple.mail", pageId: "nowhere", enabled: true },
      ],
      autoSwitchEnabled: false,
    };
    const before = JSON.stringify(config);
    expect(copyActions(config, r)).toEqual({
      format: 1,
      bindings: {
        "home/k0": { kind: "shell", command: "ls", switchPageId: "more" },
        [`home-2/${split}`]: config.bindings[`home/${split}`],
        "more/x": { kind: "openUrl", url: "https://example.com" },
        "home/k2": { kind: "multi", steps: [{ type: "delay", ms: 10 }, { type: "switchPage", pageId: "home" }] },
      },
      appRules: [{ id: "a", app: "com.apple.Safari", pageId: "more", enabled: true }],
      autoSwitchEnabled: false,
    });
    expect(JSON.stringify(config)).toBe(before);
  });
});

describe("turning the deck", () => {
  const native: Screen = { width: 320, height: 480, round: false, screenClass: "medium" }; // 3 x 4, sideways 4 x 3
  const ok = (d: LayoutDoc) => expect(validate(d, turned(native, rotationOf(d))).filter((i) => i.level === "error")).toEqual([]);

  test("upside down changes nothing but the rotation", () => {
    const d = doc({ pageId: "p", tiles: [tile("a", 2, 3)] });
    expect(turnLayout(d, native, 180)).toEqual({ ...d, rotation: 180 });
  });

  test("tiles that still fit stay where they are", () => {
    const d = doc({ pageId: "p", tiles: [tile("a", 0, 0), tile("b", 2, 2)] });
    const r = turnLayout(d, native, 90);
    expect(keys(r)).toEqual(["a@0,0", "b@2,2"]);
    expect(turnLayout(r, native, 0)).toEqual({ ...d, rotation: 0 });
  });

  test("others are laid out again in reading order", () => {
    const d = doc({ pageId: "p", tiles: Array.from({ length: 12 }, (_, i) => tile(`k${i}`, i % 3, Math.floor(i / 3))) });
    const r = turnLayout(d, native, 270);
    expect(keys(r)).toEqual(Array.from({ length: 12 }, (_, i) => `k${i}@${i % 4},${Math.floor(i / 4)}`));
    ok(r);
  });

  test("a full page with large tiles keeps every tile", () => {
    // Three wide tiles side by side with singles: in reading order this does not fit 4 x 3.
    const d = doc({ pageId: "p", cols: 3, rows: 4, tiles: [
      tile("t1", 0, 0, { rowSpan: 2 }), tile("t2", 1, 0, { rowSpan: 2 }), tile("t3", 2, 0, { rowSpan: 2 }),
      tile("t4", 0, 2, { rowSpan: 2 }), tile("t5", 1, 2, { rowSpan: 2 }), tile("t6", 2, 2, { rowSpan: 2 }),
    ] });
    const r = turnLayout(d, native, 90);
    expect(r.pages).toHaveLength(1);
    expect([r.pages[0]!.cols, r.pages[0]!.rows]).toEqual([4, 3]);
    expect(r.pages[0]!.tiles).toHaveLength(6);
    ok(r);
  });

  test("ring and carousel pages keep their order", () => {
    const d = doc({ pageId: "p", mode: "PAGE_MODE_CAROUSEL", tiles: [tile("a", 0, 0), tile("b", 7, 0)] });
    expect(turnLayout(d, native, 90).pages).toEqual(d.pages);
  });
});
