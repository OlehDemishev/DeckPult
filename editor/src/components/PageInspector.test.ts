// @vitest-environment happy-dom
import { flushSync, mount, unmount } from "svelte";
import { afterEach, expect, test } from "vitest";
import type { Rotation, Screen } from "../lib/geometry/screen";
import type { LayoutDoc } from "../lib/model/types";
import type { Editor } from "../lib/store/editor.svelte";
import PageInspector from "./PageInspector.svelte";

let app: Record<string, unknown> | undefined;
afterEach(() => {
  if (app) void unmount(app);
  app = undefined;
  document.body.innerHTML = "";
});

function mountInspector(rotation: Rotation, onTurn: (r: Rotation) => void) {
  const screen: Screen = { width: 320, height: 480, round: false, screenClass: "medium" };
  const doc: LayoutDoc = {
    format: 1,
    layoutId: "test",
    revision: 1,
    startPageId: "home",
    rotation,
    pages: [{ pageId: "home", name: "Home", tiles: [] }],
  };
  const ed = {
    t: (key: string) => key,
    doc,
    page: doc.pages[0],
    pageIndex: 0,
    screen,
    mode: "grid",
    grid: { cols: 3, rows: 2 },
    rotation,
    ringPage: 0,
    turn: onTurn,
    apply: () => true,
    pageIsOrdered: () => false,
    toast: () => {},
  } as unknown as Editor;

  app = mount(PageInspector, { target: document.body, props: { ed } });
  flushSync();
}

test("orientation control renders 4 angles with the active one checked", () => {
  const turns: Rotation[] = [];
  mountInspector(90, (r) => turns.push(r));
  const radios = Array.from(document.querySelectorAll<HTMLButtonElement>(".rotation-picker [role='radio']"));
  expect(radios.map((b) => b.textContent?.trim())).toEqual(["0°", "90°", "180°", "270°"]);
  expect(radios.map((b) => b.getAttribute("aria-checked"))).toEqual(["false", "true", "false", "false"]);

  radios[2]!.click();
  flushSync();
  expect(turns).toEqual([180]);
});
