// @vitest-environment happy-dom
import { expect, test } from "vitest";
import { placeOf } from "../model/doc";
import { type PaletteItem, paletteGroups, searchPalette } from "../model/palette";
import type { Cargo } from "./carry.svelte";
import { Editor } from "./editor.svelte";

const wait = (ms = 20) => new Promise((r) => setTimeout(r, ms));

async function open() {
  const ed = new Editor();
  await ed.init({ language: "en" });
  ed.mock!.latency = 0;
  ed.mock!.sendStepMs = 1;
  await wait(200);
  const items = paletteGroups({ t: ed.t, pluginText: ed.pluginText, plugins: ed.plugins, apps: ed.installedApps, otherPage: ed.doc!.pages[1]!.pageId }).flatMap((g) => g.items);
  const item = (id: string): PaletteItem => items.find((i) => i.id === id)!;
  return { ed, item, items };
}
const tileCargo = (ed: Editor, keyId: string): Cargo => {
  const tile = ed.page!.tiles!.find((t) => t.keyId === keyId)!;
  return { tile, binding: null, index: 0, ...placeOf(tile), gripX: 0.5, gripY: 0.5, from: { pageId: ed.page!.pageId!, keyId } };
};

test("every action of the list makes a tile the app accepts, and undo takes it back with its binding", async () => {
  const { ed, items } = await open();
  ed.addPage();
  const pageId = ed.page!.pageId!;
  for (const i of items) {
    const before = JSON.stringify(ed.doc);
    expect(ed.insertAction(i), i.id).toBe(true);
    expect(ed.issues.filter((x) => x.level === "error"), i.id).toEqual([]);
    expect(ed.hostBinding(pageId, ed.selectedKey!) ?? undefined, i.id).toEqual(i.binding);
    ed.undo();
    expect(JSON.stringify(ed.doc)).toBe(before);
    expect(Object.keys(ed.hostActions.bindings).filter((k) => k.startsWith(`${pageId}/`))).toEqual([]);
  }
});

test("a tile takes its action along to another page; undo and redo move both", async () => {
  const { ed, item } = await open();
  ed.addPage();
  const a = ed.page!.pageId!;
  ed.insertAction(item("openApp"));
  const key = ed.selectedKey!;
  ed.setHostBinding(a, key, { kind: "openApp", app: "Safari" });
  const from = ed.pageIndex;
  ed.addPage();
  const b = ed.page!.pageId!;
  ed.selectPage(from);
  ed.drop(tileCargo(ed, key), { kind: "page", pageId: b, ok: true });
  expect(ed.page!.tiles).toEqual([]);
  expect(ed.hostBinding(a, key)).toBeNull();
  expect(ed.hostBinding(b, key)).toEqual({ kind: "openApp", app: "Safari" });
  ed.undo();
  expect(ed.hostBinding(a, key)).toEqual({ kind: "openApp", app: "Safari" });
  expect(ed.hostBinding(b, key)).toBeNull();
  ed.redo();
  expect(ed.hostBinding(b, key)).toEqual({ kind: "openApp", app: "Safari" });
});

test("an action dropped on a tile replaces it in its place; a new folder brings its page and the way back", async () => {
  const { ed, item } = await open();
  const old = ed.page!.tiles!.find((t) => ed.isEditable(t))!;
  const pages = ed.doc!.pages.length;
  ed.drop({ ...tileCargo(ed, old.keyId!), from: undefined, item: item("folder") }, { kind: "replace", keyId: old.keyId!, ok: true });
  const now = ed.page!.tiles!.find((t) => t.keyId === old.keyId)!;
  expect(placeOf(now)).toEqual(placeOf(old));
  expect(ed.doc!.pages.length).toBe(pages + 1);
  const inside = ed.doc!.pages.at(-1)!;
  expect(now.targetPageId).toBe(inside.pageId);
  expect(inside.tiles!.map((t) => t.kind)).toEqual(["TILE_KIND_FOLDER"]);
  expect(ed.canDropOnPage(tileCargo(ed, old.keyId!), inside.pageId!)).toBe(false);
});

test("changes reach the deck without a press; also those made during a transfer", async () => {
  const { ed, item } = await open();
  const deck = ed.mock!.decks[0]!;
  ed.insertAction(item("keys"));
  ed.addPage();
  expect(deck.onDeck!.pages.length).not.toBe(ed.doc!.pages.length);
  await wait(1300);
  ed.addPage();
  await wait(1700);
  expect(deck.onDeck!.pages).toEqual(JSON.parse(JSON.stringify(ed.doc!.pages)));
  expect(ed.sync.state).toBe("synced");
  expect(ed.sendSoon).toBe(false);
});

test("a conflict is not overwritten by an edit, and opening another deck does not lose the pause's changes", async () => {
  const { ed } = await open();
  const [first, second] = ed.mock!.decks;
  ed.addPage();
  const pages = ed.doc!.pages.length;
  await ed.selectDevice(second!.device.deviceId);
  await wait(300);
  expect(first!.onDeck!.pages.length).toBe(pages);
  expect(ed.sync.state).toBe("conflict");
  const before = JSON.stringify(second!.onDeck);
  ed.addPage();
  await wait(1400);
  expect(JSON.stringify(second!.onDeck)).toBe(before);
  expect(ed.sync.state).toBe("conflict");
});

test("the search finds actions by name, hint and group", async () => {
  const { ed } = await open();
  const groups = paletteGroups({ t: ed.t, pluginText: ed.pluginText, plugins: ed.plugins, apps: ed.installedApps });
  expect(searchPalette(groups, "safari").flatMap((g) => g.items.map((i) => i.name))).toEqual(["Safari"]);
  expect(searchPalette(groups, "zzz")).toEqual([]);
  expect(groups.flatMap((g) => g.items).some((i) => i.id === "page")).toBe(false);
});
