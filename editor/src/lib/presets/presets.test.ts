import { describe, expect, test } from "vitest";
import { BOARDS } from "../boards";
import { screenOf } from "../geometry/screen";
import { SYMBOLS } from "../icons/symbols";
import { MODIFIER } from "../model/types";
import { validate } from "../model/validate";
import { PRESETS, appendPresetPages, fillLamps, preparePreset, presetsByCategory, enlargeControls } from "./presets";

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
    expect(two.layout.pages.map((p) => p.name)).toEqual(["Smart home", "Desk", "Shelf", "Desk: colours", "Shelf: colours"]);
    expect(two.bindings!.lamp2).toMatchObject({ actionId: "lamp_open", params: { deviceId: "bf2" } });
    expect(two.bindings!["red-2"]).toMatchObject({ actionId: "lamp_colour", params: { deviceId: "bf2", colour: "red" } });
    expect(JSON.stringify(two)).not.toContain("$lamp");
  });

  test("shows only what a device can do; one that never answered gets everything", () => {
    const keys = (lamp: Parameters<typeof fillLamps>[1][number]) => tilesOf(fillLamps(pack, [lamp]), 1).map((t) => t.keyId);
    expect(keys({ value: "s", label: "Socket", state: "online", can: { dim: false, white: false, colour: false, timer: false } })).toEqual(["power-1", "back-1"]);
    expect(keys({ value: "w", label: "White", state: "offline", can: { ...all, colour: false, timer: false } })).toEqual(["brightness-1", "power-1", "tone-1", "white-1", "back-1"]);
    expect(keys({ value: "n", label: "New", state: "offline", can: { dim: false, white: false, colour: false, timer: false } })).toHaveLength(7);
  });

  test("each page is one view, with large controls where there is room", () => {
    const wide = { width: 480, height: 320, round: false, screenClass: "medium" as const };
    const lay = (screen: typeof wide) =>
      preparePreset(enlargeControls(fillLamps(pack, [{ value: "a", label: "Desk", state: "online", can: all }]), screen), "macos", screen, {}, (n) => n);
    for (const screen of [wide, { ...wide, width: 320, height: 480 }]) {
      const { doc, extraPages } = lay(screen);
      expect([extraPages, ...doc.pages.map((p) => p.tiles!.length)]).toEqual([0, 2, 7, 11]);
      expect(doc.pages[1]!.tiles![0]).toMatchObject({ keyId: "brightness-1", colSpan: 2, rowSpan: 2 });
    }
    const small = lay({ width: 240, height: 320, round: false, screenClass: "medium" as const });
    expect(small.doc.pages[1]!.tiles![0]!.rowSpan ?? 1).toBe(1);
  });

  test("the colours are a page of their own, and lead back to the lamp", () => {
    const two = fillLamps(pack, [{ value: "a", label: "Desk", state: "online", can: all }, { value: "b", label: "Hall", state: "online", can: { ...all, colour: false } }]);
    expect(two.layout.pages.map((p) => [p.pageId, p.name])).toEqual([["lamps", "Smart home"], ["lamp-1", "Desk"], ["lamp-2", "Hall"], ["colours-1", "Desk: colours"]]);
    const target = (page: number, key: string) => tilesOf(two, page).find((t) => t.keyId === key)?.targetPageId;
    expect([target(1, "colours-1"), target(1, "back-1"), target(3, "colours_back-1"), target(2, "colours-2")]).toEqual(["colours-1", "lamps", "lamp-1", undefined]);
    expect(tilesOf(two, 3).map((t) => t.label)).toEqual(["White", "Warm white", "Yellow", "Orange", "Red", "Pink", "Purple", "Blue", "Teal", "Green", "Back"]);
  });

  test("without lamps the first one's tiles wait for a choice", () => {
    const none = fillLamps(pack, []);
    expect(none.bindings!.lamp1).toMatchObject({ params: { deviceId: "" } });
    expect(none.bindings!["brightness-1"]).toMatchObject({ params: { deviceId: "" } });
    expect(none.bindings!.lamp2).toBeUndefined();
    expect(none.bindings!.all_off).toBeDefined();
  });
});
