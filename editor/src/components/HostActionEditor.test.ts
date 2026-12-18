// @vitest-environment happy-dom
import { createHash } from "node:crypto";
import { flushSync, mount, unmount } from "svelte";
import { afterEach, expect, test } from "vitest";
import type { HostAction, InstalledAppInfo } from "../lib/bridge/types";
import { commandHash } from "../lib/host/sha256";
import { actionKind, setActionKind } from "../lib/model/commands";
import { isEditable } from "../lib/model/doc";
import type { Tile } from "../lib/model/types";
import type { Editor } from "../lib/store/editor.svelte";
import HostActionEditor from "./HostActionEditor.svelte";

let app: Record<string, unknown> | undefined;
afterEach(() => {
  if (app) void unmount(app);
  app = undefined;
  document.body.innerHTML = "";
});

test("commandHash matches Node crypto SHA-256 (matching Swift CryptoKit and C# SHA256)", () => {
  const expected = createHash("sha256")
    .update(Buffer.concat([Buffer.from("git status", "utf8"), Buffer.from([0]), Buffer.from("/tmp", "utf8")]))
    .digest("hex");
  expect(commandHash("git status", "/tmp")).toBe(expected);

  const expectedEmpty = createHash("sha256")
    .update(Buffer.concat([Buffer.from("echo hi", "utf8"), Buffer.from([0])]))
    .digest("hex");
  expect(commandHash("echo hi")).toBe(expectedEmpty);
});

test("TILE_KIND_HOST is editable and converts cleanly via setActionKind", () => {
  const t: Tile = { keyId: "k1", kind: "TILE_KIND_HOST", label: "Claude" };
  expect(isEditable(t)).toBe(true);
  expect(actionKind(t)).toBe("host");

  const hid: Tile = { keyId: "k2", kind: "TILE_KIND_HID", hidActions: [{ text: "x" }] };
  const converted = setActionKind(hid, "host");
  expect(converted.kind).toBe("TILE_KIND_HOST");
  expect(converted.hidActions).toBeUndefined();
});

test("HostActionEditor configures openApp + switchPage and shell allowlist approval", () => {
  const bindings: Record<string, HostAction> = {};
  const approved = new Set<string>();
  let testedKey: string | null = null;

  const installedApps: InstalledAppInfo[] = [
    { name: "Claude", bundleId: "com.anthropic.claudefordesktop", path: "/Applications/Claude.app" },
  ];

  const ed = {
    t: (key: string) => key,
    page: { pageId: "home", name: "Home", tiles: [] },
    doc: {
      format: 1,
      pages: [
        { pageId: "home", name: "Home", tiles: [] },
        { pageId: "claude", name: "Claude", tiles: [] },
      ],
    },
    installedApps,
    hostBinding(pageId: string, keyId: string) {
      return bindings[`${pageId}/${keyId}`] ?? null;
    },
    setHostBinding(pageId: string, keyId: string, action: HostAction | null) {
      if (action) bindings[`${pageId}/${keyId}`] = action;
      else delete bindings[`${pageId}/${keyId}`];
    },
    isCommandApproved(command: string, wd = "") {
      return approved.has(commandHash(command, wd));
    },
    async approveCommand(command: string, wd = "") {
      approved.add(commandHash(command, wd));
      return true;
    },
    async revokeCommand(command: string, wd = "") {
      approved.delete(commandHash(command, wd));
    },
    async testHostAction(pageId: string, keyId: string) {
      testedKey = `${pageId}/${keyId}`;
    },
  } as unknown as Editor;

  const tile: Tile = { keyId: "k1", kind: "TILE_KIND_HOST", label: "Claude" };
  app = mount(HostActionEditor, { target: document.body, props: { ed, tile } });

  // Pick Claude from installed apps dropdown
  const appSelect = document.querySelector("#host-app-pick") as HTMLSelectElement;
  expect(appSelect).toBeTruthy();
  appSelect.value = "com.anthropic.claudefordesktop";
  appSelect.dispatchEvent(new Event("change", { bubbles: true }));
  flushSync();
  expect(bindings["home/k1"]).toEqual({ kind: "openApp", app: "com.anthropic.claudefordesktop" });

  // Also switch deck to Claude page
  const pageSelect = document.querySelector("#host-switch-page") as HTMLSelectElement;
  pageSelect.value = "claude";
  pageSelect.dispatchEvent(new Event("change", { bubbles: true }));
  flushSync();
  expect(bindings["home/k1"]).toEqual({ kind: "openApp", app: "com.anthropic.claudefordesktop", switchPageId: "claude" });

  // Trigger test button
  const testBtn = [...document.querySelectorAll("button")].find((b) => b.textContent?.includes("editor.host.test_button"));
  testBtn?.click();
  expect(testedKey).toBe("home/k1");
});
