import { describe, expect, test } from "vitest";
import { BOARDS } from "../boards";
import { screenOf } from "../geometry/screen";
import { SYMBOLS } from "../icons/symbols";
import { MODIFIER } from "../model/types";
import { validate } from "../model/validate";
import { PRESETS, appendPresetPages, fillLamps, preparePreset, presetsByCategory, fitDevicePages } from "./presets";

const split = (name: string, n: number) => `${name} (${n})`;

describe("bundled preset packs", () => {
  test("has separate Content Creator and Other Professions packs", () => {
    expect(presetsByCategory("creator").length).toBeGreaterThanOrEqual(4);
    expect(presetsByCategory("professions").length).toBeGreaterThanOrEqual(4);
  });

  test.each(PRESETS)("$id has valid symbols, metadata, and reflows cleanly onto every Tier 1 board", (preset) => {
    expect(preset.presetVersion).toBe(1);
    expect(preset.apps.length).toBeGreaterThan(0);
    expect(preset.layout.format).toBe(1);
    expect(preset.layout.pages.length).toBeGreaterThan(0);

    for (const p of preset.layout.pages) {
      for (const t of p.tiles ?? []) {
        if (t.iconId?.startsWith("sym:")) expect(t.iconId.slice(4) in SYMBOLS).toBe(true);
        if (t.toggleOn?.iconId?.startsWith("sym:")) expect(t.toggleOn.iconId.slice(4) in SYMBOLS).toBe(true);
      }
    }

    for (const board of BOARDS) {
      const screen = screenOf({
        width: board.display.width,
        height: board.display.height,
        shape: board.display.shape,
        boardId: board.id,
      });
      for (const platform of ["macos", "windows"] as const) {
        const res = preparePreset(preset, platform, screen, { layoutId: "test", revision: 1 }, split);
        const issues = validate(res.doc, screen).filter((i) => i.level === "error");
        expect(issues).toEqual([]);
      }
    }
  });

  test("the window pack binds every tile to the window plugin, also on the small decks", () => {
    const pack = PRESETS.find((p) => p.id === "prof-window-management")!;
    for (const board of BOARDS) {
      const screen = screenOf({ width: board.display.width, height: board.display.height, shape: board.display.shape, boardId: board.id });
      const res = preparePreset(pack, "macos", screen, { layoutId: "test", revision: 1 }, split);
      const keys = res.doc.pages.flatMap((p) => p.tiles ?? []).map((t) => t.keyId!);
      expect(keys.length).toBe(9);
      for (const key of keys) expect(pack.bindings?.[key]).toMatchObject({ kind: "plugin", pluginId: "window-management" });
    }
  });

  test("adapts Cmd shortcuts to Ctrl on Windows when enabled, and preserves OBS F-keys", () => {
    const screen = screenOf({ width: 1024, height: 600, shape: "rect", boardId: "waveshare-esp32-s3-touch-lcd-7b" });
    const dev = PRESETS.find((p) => p.id === "prof-developer")!;
    const winDev = preparePreset(dev, "windows", screen, {}, split).doc;
    const quickOpen = winDev.pages[0]!.tiles!.find((t) => t.keyId === "open")!;
    expect(quickOpen.hidActions?.[0]?.hotkey?.modifiers).toBe(MODIFIER.ctrl);

    const obs = PRESETS.find((p) => p.id === "creator-streaming-obs")!;
    const winObs = preparePreset(obs, "windows", screen, {}, split).doc;
    expect(winObs.pages[0]!.tiles![0]!.hidActions?.[0]?.hotkey?.keycodes).toEqual([104]);
  });

  test("appendPresetPages keeps page IDs unique and rewrites folder targets", () => {
    const dev = PRESETS.find((p) => p.id === "prof-developer")!;
    const first = dev.layout;
    const merged = appendPresetPages(first, dev.layout);
    expect(merged).not.toBeNull();
    const ids = merged!.doc.pages.map((p) => p.pageId);
    expect(new Set(ids).size).toBe(ids.length);
    const addedIde = merged!.doc.pages[merged!.firstAddedIndex]!;
    const addedGit = merged!.doc.pages[merged!.firstAddedIndex + 1]!;
    const folder = addedIde.tiles!.find((t) => t.keyId === "git_dir")!;
    expect(folder.targetPageId).toBe(addedGit.pageId);
  });
});

describe("Smart home pack", () => {
  const pack = PRESETS.find((p) => p.id === "home-smart")!;
  const tilesOf = (p: typeof pack, page = 0) => p.layout.pages[page]!.tiles!;
  const all = { dim: true, white: true, colour: true, timer: true };

  test("every tile that needs the computer has an action, and every action a tile", () => {
    const tiles = pack.layout.pages.flatMap((p) => p.tiles!).filter((t) => t.kind !== "TILE_KIND_FOLDER");
    expect(tiles.map((t) => t.keyId).sort()).toEqual(Object.keys(pack.bindings!).sort());
  });

  test("lists the user's devices and gives each a page of its own", () => {
    const two = fillLamps(pack, [{ value: "bf1", label: "Desk", state: "online", can: all }, { value: "bf2", label: "Shelf", state: "online", can: all }]);
    expect(tilesOf(two).map((t) => t.label)).toEqual(["Desk", "Shelf", "All off"]);
    expect(two.layout.pages.map((p) => p.name)).toEqual(["Smart home", "Desk", "Shelf"]);
    expect(two.bindings!.lamp2).toMatchObject({ actionId: "lamp_open", params: { deviceId: "bf2" } });
    expect(two.bindings!["red-2"]).toMatchObject({ actionId: "lamp_colour", params: { deviceId: "bf2", colour: "red" } });
    expect(JSON.stringify(two)).not.toContain("$lamp");
  });

  test("shows only what a device can do; one that never answered gets everything", () => {
    const keys = (lamp: Parameters<typeof fillLamps>[1][number]) => tilesOf(fillLamps(pack, [lamp]), 1).map((t) => t.keyId);
    expect(keys({ value: "s", label: "Socket", state: "online", can: { dim: false, white: false, colour: false, timer: false } })).toEqual(["power-1", "back-1"]);
    expect(keys({ value: "w", label: "White", state: "offline", can: { ...all, colour: false, timer: false } })).toEqual(["brightness-1", "power-1", "back-1", "tone-1", "white-1", "warm-1"]);
    expect(keys({ value: "n", label: "New", state: "offline", can: { dim: false, white: false, colour: false, timer: false } })).toHaveLength(15);
  });

  test("a lamp's page is one view: the deck's grid if all fits, else a finer one with a large brightness", () => {
    const wide = { width: 480, height: 320, round: false, screenClass: "medium" as const };
    const lay = (screen: typeof wide, can: Record<string, boolean>) => {
      const fit = fitDevicePages(fillLamps(pack, [{ value: "a", label: "Desk", state: "online", can }]), screen);
      return preparePreset(fit.preset, "macos", screen, {}, (n) => n, fit.grids);
    };
    for (const [screen, cols, rows] of [[wide, 5, 4], [{ ...wide, width: 320, height: 480 }, 4, 5]] as const) {
      const { doc, extraPages } = lay(screen, all);
      expect([extraPages, doc.pages[0]!.cols, doc.pages[1]!.cols, doc.pages[1]!.rows]).toEqual([0, undefined, cols, rows]);
      expect(doc.pages[1]!.tiles).toHaveLength(15);
      expect(doc.pages[1]!.tiles![0]).toMatchObject({ keyId: "brightness-1", colSpan: 2, rowSpan: 2 });
    }
    const white = lay(wide, { ...all, colour: false });
    expect([white.extraPages, white.doc.pages[1]!.cols, white.doc.pages[1]!.tiles!.length]).toEqual([0, undefined, 7]);
    // Too small for one view: more pages, one place a tile.
    expect(lay({ width: 240, height: 320, round: false, screenClass: "medium" as const }, all).extraPages).toBeGreaterThan(0);
  });

  test("the colour keys show their colour and no words", () => {
    const keys = pack.layout.pages[1]!.tiles!.filter((t) => t.bgColor !== undefined);
    expect(keys.map((t) => [t.label, t.iconId])).toEqual(Array(10).fill([undefined, undefined]));
    expect(new Set(keys.map((t) => t.bgColor)).size).toBe(10);
  });

  test("without lamps the first one's tiles wait for a choice", () => {
    const none = fillLamps(pack, []);
    expect(none.bindings!.lamp1).toMatchObject({ params: { deviceId: "" } });
    expect(none.bindings!["brightness-1"]).toMatchObject({ params: { deviceId: "" } });
    expect(none.bindings!.lamp2).toBeUndefined();
    expect(none.bindings!.all_off).toBeDefined();
  });
});
