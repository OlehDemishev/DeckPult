import { describe, expect, test } from "vitest";
import { BOARDS } from "../boards";
import { screenOf } from "../geometry/screen";
import { SYMBOLS } from "../icons/symbols";
import { MODIFIER } from "../model/types";
import { validate } from "../model/validate";
import { PRESETS, appendPresetPages, fillLamps, preparePreset, presetsByCategory, widenLamps } from "./presets";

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
  const tilesOf = (p: typeof pack) => p.layout.pages[0]!.tiles!;

  test("every tile that needs the computer has an action, and every action a tile", () => {
    expect(tilesOf(pack).map((t) => t.keyId).sort()).toEqual(Object.keys(pack.bindings!).sort());
  });

  test("takes the user's lamps and leaves out tiles for lamps they do not have", () => {
    const two = fillLamps(pack, [{ value: "bf1", label: "Desk" }, { value: "bf2", label: "Shelf" }]);
    expect(tilesOf(two).map((t) => t.label)).toEqual(expect.arrayContaining(["Desk", "Shelf", "All off"]));
    expect(tilesOf(two).some((t) => t.keyId === "lamp3")).toBe(false);
    expect(two.bindings!.lamp2).toMatchObject({ actionId: "lamp_toggle", params: { deviceId: "bf2" } });
    expect(JSON.stringify(two)).not.toContain("$lamp");
  });

  test("one lamp gets a wide tile where the page has room", () => {
    const one = widenLamps(fillLamps(pack, [{ value: "bf1", label: "Desk" }]));
    expect(tilesOf(one).filter((t) => t.colSpan === 2).map((t) => t.keyId)).toEqual(["lamp1"]);
  });

  test("without lamps the first one's tiles wait for a choice", () => {
    const none = fillLamps(pack, []);
    expect(none.bindings!.lamp1).toMatchObject({ params: { deviceId: "" } });
    expect(none.bindings!.lamp2).toBeUndefined();
    expect(none.bindings!.all_off).toBeDefined();
  });
});
