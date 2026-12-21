import { expect, test } from "vitest";
import type { LayoutDoc } from "../model/types";
import { exportLayoutJson, parseImportedPreset, presetFileName } from "./io";

test("exportLayoutJson strips device layoutId/revision and round-trips through parseImportedPreset", () => {
  const doc: LayoutDoc = {
    format: 1,
    layoutId: "device-uuid-123",
    revision: 9,
    startPageId: "p1",
    rotation: 90,
    wallpaper: "wp:aurora",
    transition: "PAGE_TRANSITION_SLIDE",
    pages: [
      { pageId: "p1", name: "Home", cols: 4, rows: 3, tiles: [{ keyId: "k1", kind: "TILE_KIND_HID", label: "Copy" }] },
    ],
  };
  const json = exportLayoutJson(doc, "My Studio Deck");
  const parsed = parseImportedPreset(json);
  expect(parsed.ok).toBe(true);
  if (parsed.ok) {
    expect(parsed.name).toBe("My Studio Deck");
    expect(parsed.doc.layoutId).toBeUndefined();
    expect(parsed.doc.revision).toBeUndefined();
    expect(parsed.doc.wallpaper).toBe("wp:aurora");
    expect(parsed.doc.rotation).toBe(90);
    expect(parsed.doc.pages).toHaveLength(1);
  }
});

test("parseImportedPreset also accepts raw LayoutDoc JSON and rejects invalid files", () => {
  const raw = JSON.stringify({ format: 1, pages: [{ pageId: "home", name: "Home", tiles: [] }] });
  const ok = parseImportedPreset(raw);
  expect(ok.ok).toBe(true);

  expect(parseImportedPreset("not json").ok).toBe(false);
  expect(parseImportedPreset(JSON.stringify({ format: 99, pages: [] })).ok).toBe(false);
  expect(parseImportedPreset(JSON.stringify({ format: 1, pages: [{ pageId: "bad id!" }] })).ok).toBe(false);
  expect(presetFileName("DeckPult 1EC0!")).toBe("deckpult-1ec0.deckpult.json");
});
