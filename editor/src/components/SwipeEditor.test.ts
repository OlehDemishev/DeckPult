// @vitest-environment happy-dom
import { flushSync, mount, unmount } from "svelte";
import { afterEach, expect, test } from "vitest";
import { screenOf } from "../lib/geometry/screen";
import { applySwipesToAllPages, deletePage, setPageSwipe, swipeActionName, swipeBindingOf } from "../lib/model/commands";
import type { LayoutDoc } from "../lib/model/types";
import { validate } from "../lib/model/validate";
import type { Editor } from "../lib/store/editor.svelte";
import SwipeEditor from "./SwipeEditor.svelte";

let app: Record<string, unknown> | undefined;
afterEach(() => {
  if (app) void unmount(app);
  app = undefined;
  document.body.innerHTML = "";
});

test("swipe model commands set, validate, propagate, and clean up deleted targets", () => {
  const screen = screenOf({ width: 320, height: 480, shape: "rect", boardId: "lcdwiki-es3c35p" });
  let doc: LayoutDoc = {
    format: 1,
    layoutId: "t",
    revision: 1,
    startPageId: "p1",
    pages: [
      { pageId: "p1", name: "One", tiles: [] },
      { pageId: "p2", name: "Two", tiles: [] },
    ],
  };

  doc = setPageSwipe(doc, 0, "up", { action: "SWIPE_ACTION_OPEN_PAGE", targetPageId: "p2" });
  doc = setPageSwipe(doc, 0, "down", { action: "SWIPE_ACTION_HID", hidActions: [{ media: "MEDIA_KEY_MUTE" }] });
  expect(validate(doc, screen).filter((i) => i.level === "error")).toEqual([]);
  expect(swipeActionName(swipeBindingOf(doc.pages[0]!, "up"))).toBe("open_page");
  expect(swipeActionName(swipeBindingOf(doc.pages[0]!, "left"))).toBe("default");

  // Propagate to all pages: p2 gets down=HID, skips up=open_page(p2) since p2 cannot open itself.
  doc = applySwipesToAllPages(doc, 0);
  expect(swipeActionName(swipeBindingOf(doc.pages[1]!, "down"))).toBe("hid");
  expect(swipeActionName(swipeBindingOf(doc.pages[1]!, "up"))).toBe("default");

  // Deleting p2 clears p1's open_page swipe pointing to p2.
  const trimmed = deletePage(doc, 1)!;
  expect(swipeBindingOf(trimmed.pages[0]!, "up")).toBeUndefined();
  expect(swipeActionName(swipeBindingOf(trimmed.pages[0]!, "down"))).toBe("hid");
});

test("SwipeEditor renders all 4 directions and updates selected swipe action", () => {
  let doc: LayoutDoc = {
    format: 1,
    layoutId: "t",
    revision: 1,
    startPageId: "p1",
    pages: [
      { pageId: "p1", name: "One", tiles: [] },
      { pageId: "p2", name: "Two", tiles: [] },
    ],
  };
  const ed = {
    t: (key: string) => key,
    get doc() {
      return doc;
    },
    get page() {
      return doc.pages[0];
    },
    pageIndex: 0,
    platform: "macos",
    apply(fn: (d: LayoutDoc) => LayoutDoc | null) {
      const next = fn(doc);
      if (next) doc = next;
      return !!next;
    },
    toast: () => {},
  } as unknown as Editor;

  app = mount(SwipeEditor, { target: document.body, props: { ed } });
  flushSync();

  const tabs = document.querySelectorAll<HTMLButtonElement>(".dir-grid [role='tab']");
  expect(tabs.length).toBe(4);

  // Switch to Swipe Down (index 3) and choose HID action.
  tabs[3]!.click();
  flushSync();
  const select = document.querySelector<HTMLSelectElement>("#swipe-action")!;
  select.value = "hid";
  select.dispatchEvent(new Event("change", { bubbles: true }));
  flushSync();

  expect(swipeActionName(swipeBindingOf(doc.pages[0]!, "down"))).toBe("hid");
});
