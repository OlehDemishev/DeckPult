// @vitest-environment happy-dom
import { flushSync, mount, unmount } from "svelte";
import { afterEach, expect, test } from "vitest";
import type { Device } from "../lib/bridge/types";
import type { LayoutDoc } from "../lib/model/types";
import type { Editor } from "../lib/store/editor.svelte";
import Sidebar from "./Sidebar.svelte";

let app: Record<string, unknown> | undefined;
afterEach(() => {
  if (app) void unmount(app);
  app = undefined;
  document.body.innerHTML = "";
});

// happy-dom's HTMLDialogElement may lack showModal/close; stub them so Dialog mounts cleanly.
if (typeof HTMLDialogElement !== "undefined" && !HTMLDialogElement.prototype.showModal) {
  HTMLDialogElement.prototype.showModal = function () {
    this.setAttribute("open", "");
  };
  HTMLDialogElement.prototype.close = function () {
    this.removeAttribute("open");
  };
}

test("confirming page deletion passes the numeric page index before clearing the dialog", async () => {
  const deleted: number[] = [];
  const doc: LayoutDoc = {
    format: 1,
    layoutId: "test",
    revision: 1,
    startPageId: "p1",
    pages: [
      { pageId: "p1", name: "Main", tiles: [] },
      { pageId: "p2", name: "Second", tiles: [] },
    ],
  };
  const device: Device = {
    deviceId: "dp-1",
    name: "Deck",
    boardId: "lcdwiki-es3c35p",
    width: 320,
    height: 480,
    shape: "rect",
    connected: true,
    link: "usb",
    usbHid: true,
    ble: true,
    wifi: true,
    firmwareVersion: "0.1.0",
    firmwareMismatch: false,
    sync: { state: "synced", progress: null, error: null },
  };
  const ed = {
    t: (key: string) => key,
    devices: [device],
    deviceId: device.deviceId,
    device,
    doc,
    foreignFormat: false,
    pageIndex: 0,
    screen: { width: 320, height: 480, round: false, screenClass: "medium" },
    deletePage: (i: number) => deleted.push(i),
    selectPage: () => {},
    selectDevice: async () => {},
    addPage: () => {},
    duplicatePage: () => {},
    movePage: () => {},
    renameDevice: async () => {},
    forgetDevice: async () => {},
    apply: () => true,
  } as unknown as Editor;

  app = mount(Sidebar, { target: document.body, props: { ed, oncopy: () => {} } });
  flushSync();

  // Open the menu on the second page (index 1) and click "editor.page.delete".
  const pageMenus = document.querySelectorAll<HTMLButtonElement>(".row.page .trigger");
  expect(pageMenus.length).toBe(2);
  pageMenus[1]!.click();
  await Promise.resolve();
  flushSync();

  const deleteItem = Array.from(document.querySelectorAll<HTMLButtonElement>('[role="menuitem"]')).find(
    (b) => b.textContent?.trim() === "editor.page.delete",
  );
  expect(deleteItem).toBeDefined();
  deleteItem!.click();
  flushSync();

  const confirmBtn = document.querySelector<HTMLButtonElement>("dialog .btn.danger.solid");
  expect(confirmBtn).not.toBeNull();
  confirmBtn!.click();
  flushSync();

  expect(deleted).toEqual([1]);
});
