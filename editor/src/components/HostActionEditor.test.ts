// @vitest-environment happy-dom
import { createHash } from "node:crypto";
import { flushSync, mount, unmount } from "svelte";
import { afterEach, expect, test, vi } from "vitest";
import type { HostAction, InstalledAppInfo, PluginManifest } from "../lib/bridge/types";
import { commandHash } from "../lib/host/sha256";
import { actionKind, setActionKind } from "../lib/model/commands";
import { isEditable } from "../lib/model/doc";
import type { LayoutDoc, Tile } from "../lib/model/types";
import { Editor } from "../lib/store/editor.svelte";
import AppApproval from "./AppApproval.svelte";
import HostActionEditor from "./HostActionEditor.svelte";
import PluginsDialog from "./PluginsDialog.svelte";
import SmartHomeDialog from "./SmartHomeDialog.svelte";
import WidgetEncoderEditor from "./WidgetEncoderEditor.svelte";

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

test("HostActionEditor selects plugin action and updates parameters", () => {
  const bindings: Record<string, HostAction> = {};
  const plugins: PluginManifest[] = [
    {
      id: "smart-home",
      name: "Smart Home",
      version: "0.1.0",
      description: "HA + Tuya Local",
      actions: [
        {
          id: "ha_toggle",
          name: "HA Toggle",
          description: "Toggle Home Assistant entity",
          params: [
            { key: "entityId", label: "Entity ID", type: "text", defaultValue: "light.desk" },
          ],
        },
      ],
      settings: [],
    },
  ];

  const ed = {
    t: (key: string) => key,
    pluginText: (text = "") => text,
    page: { pageId: "home", name: "Home", tiles: [] },
    doc: { format: 1, pages: [{ pageId: "home", name: "Home", tiles: [] }] },
    installedApps: [],
    plugins,
    pluginsConnected: true,
    hostBinding(pageId: string, keyId: string) {
      return bindings[`${pageId}/${keyId}`] ?? null;
    },
    setHostBinding(pageId: string, keyId: string, action: HostAction | null) {
      if (action) bindings[`${pageId}/${keyId}`] = action;
      else delete bindings[`${pageId}/${keyId}`];
    },
    isCommandApproved: () => false,
    approveCommand: async () => true,
    revokeCommand: async () => {},
    testHostAction: async () => {},
    refreshPlugins: async () => {},
  } as unknown as Editor;

  const tile: Tile = { keyId: "k2", kind: "TILE_KIND_HOST", label: "Lamp" };
  app = mount(HostActionEditor, { target: document.body, props: { ed, tile } });

  const kindSelect = document.querySelector("#host-kind") as HTMLSelectElement;
  kindSelect.value = "plugin";
  kindSelect.dispatchEvent(new Event("change", { bubbles: true }));
  flushSync();

  expect(bindings["home/k2"]).toEqual({
    kind: "plugin",
    pluginId: "smart-home",
    actionId: "ha_toggle",
    params: { entityId: "light.desk" },
  });

  // Remount with the saved plugin binding (stub is non-reactive) and update parameter value
  void unmount(app);
  app = mount(HostActionEditor, { target: document.body, props: { ed, tile } });

  const entityInput = document.querySelector("#plugin-param-entityId") as HTMLInputElement;
  expect(entityInput).toBeTruthy();
  expect(entityInput.value).toBe("light.desk");
  entityInput.value = "switch.office";
  entityInput.dispatchEvent(new Event("input", { bubbles: true }));
  flushSync();

  expect(bindings["home/k2"]).toEqual({
    kind: "plugin",
    pluginId: "smart-home",
    actionId: "ha_toggle",
    params: { entityId: "switch.office" },
  });
});

test("PluginsDialog loads, displays Claude hook snippet, and saves plugin settings", async () => {
  const saved: Record<string, Record<string, unknown>> = {};
  const plugins: PluginManifest[] = [
    {
      id: "claude-code",
      name: "Claude Code",
      version: "0.1.0",
      description: "Claude Code integration",
      actions: [{ id: "confirm", name: "Confirm", description: "Confirm tool", params: [] }],
      settings: [{ key: "hookPort", label: "Hook port", type: "number", defaultValue: 47832 }],
    },
  ];

  const ed = {
    t: (key: string) => key,
    pluginText: (text = "") => text,
    plugins,
    pluginsConnected: true,
    refreshPlugins: async () => {},
    getPluginSettings: async () => ({ hookPort: 47999 }),
    savePluginSettings: async (id: string, data: Record<string, unknown>) => {
      saved[id] = data;
      return true;
    },
  } as unknown as Editor;

  app = mount(PluginsDialog, { target: document.body, props: { ed, onclose: () => {}, onhome: () => {} } });
  await Promise.resolve();
  await Promise.resolve();
  flushSync();

  const snippet = document.querySelector(".snippet");
  expect(snippet?.textContent).toContain("http://127.0.0.1:47999/hook/permission");

  const portInput = document.querySelector("#plugin-set-hookPort") as HTMLInputElement;
  expect(portInput.value).toBe("47999");
  portInput.value = "48001";
  portInput.dispatchEvent(new Event("input", { bubbles: true }));
  flushSync();

  const saveBtn = [...document.querySelectorAll("button")].find((b) =>
    b.textContent?.includes("editor.plugins.save_settings"),
  );
  saveBtn?.click();
  await Promise.resolve();
  expect(saved["claude-code"]).toEqual({ hookPort: 48001 });
});

test("PluginsDialog sends a pairing code once and shows what the plugin reports", async () => {
  vi.useFakeTimers();
  const stored: Record<string, unknown> = { haUrl: "http://ha", matterStatus: "" };
  const saves: Record<string, unknown>[] = [];
  const ed = {
    t: (key: string) => key,
    pluginText: (text = "") => text,
    plugins: [{
      id: "acme", name: "Smart Home", version: "1", description: "", actions: [],
      settings: [
        { key: "haUrl", label: "URL", type: "text" },
        { key: "matterPairingCode", label: "Code", type: "text", once: true },
        { key: "matterStatus", label: "Status", type: "text", readOnly: true },
      ],
    }] satisfies PluginManifest[],
    pluginsConnected: true,
    refreshPlugins: async () => {},
    getPluginSettings: async () => ({ ...stored }),
    savePluginSettings: async (_id: string, data: Record<string, unknown>) => {
      saves.push(data);
      return true;
    },
  } as unknown as Editor;
  app = mount(PluginsDialog, { target: document.body, props: { ed, onclose: () => {}, onhome: () => {} } });
  await vi.advanceTimersByTimeAsync(0);
  flushSync();
  const input = (key: string) => document.querySelector(`#plugin-set-${key}`) as HTMLInputElement;
  const save = async () => {
    [...document.querySelectorAll("button")].find((b) => b.textContent?.includes("editor.plugins.save_settings"))!.click();
    await vi.advanceTimersByTimeAsync(0);
    flushSync();
  };
  expect(input("matterStatus").readOnly).toBe(true);
  input("matterPairingCode").value = "34970112332";
  input("matterPairingCode").dispatchEvent(new Event("input", { bubbles: true }));
  flushSync();
  await save();
  expect(saves).toEqual([{ haUrl: "http://ha", matterPairingCode: "34970112332" }]);
  expect(input("matterPairingCode").value).toBe("");

  // The plugin reports; what the user types meanwhile stays.
  input("haUrl").value = "http://new";
  input("haUrl").dispatchEvent(new Event("input", { bubbles: true }));
  stored.matterStatus = "Added: Plug";
  await vi.advanceTimersByTimeAsync(1600);
  flushSync();
  expect(input("matterStatus").value).toBe("Added: Plug");
  expect(input("haUrl").value).toBe("http://new");
  await save();
  expect(saves[1]).toEqual({ haUrl: "http://new" });
});

test("an app outside the usual folders shows the approval box; an installed one does not", async () => {
  vi.useFakeTimers();
  const calls: string[] = [];
  let approved = false;
  const ed = {
    t: (key: string) => key,
    appApproval: async (method: string, name: string) => {
      calls.push(`${method} ${name}`);
      if (method === "apps.approve") approved = true;
      return { needed: name.startsWith("/tmp/"), approved };
    },
  } as unknown as Editor;

  app = mount(AppApproval, { target: document.body, props: { ed, app: "Claude" } });
  await vi.advanceTimersByTimeAsync(300);
  flushSync();
  expect(document.querySelector(".allow-box")).toBeNull();
  void unmount(app);

  app = mount(AppApproval, { target: document.body, props: { ed, app: "/tmp/Other.app" } });
  await vi.advanceTimersByTimeAsync(300);
  flushSync();
  const button = document.querySelector(".allow-box button") as HTMLButtonElement;
  expect(button.textContent).toBe("editor.host.approve");
  button.click();
  await vi.advanceTimersByTimeAsync(0);
  flushSync();
  expect(document.querySelector(".allow-box.approved")).toBeTruthy();
  expect(calls).toEqual(["apps.approval Claude", "apps.approval /tmp/Other.app", "apps.approve /tmp/Other.app"]);
  vi.useRealTimers();
});

test("manifest texts show in the editor's language, and the plain text of a third-party plugin as it is", async () => {
  const ed = new Editor();
  await ed.init({ language: "uk" });
  ed.mock!.mockPlugins.push({
    id: "acme",
    name: "Acme Lights",
    version: "1.0.0",
    description: "Third-party plugin",
    actions: [],
    settings: [{ key: "host", label: "Bridge address", type: "text", placeholder: "10.0.0.2" }],
  });
  await ed.refreshPlugins();
  app = mount(PluginsDialog, { target: document.body, props: { ed, onclose: () => {}, onhome: () => {} } });
  flushSync();
  const cards = [...document.querySelectorAll<HTMLElement>(".plugin-card")];
  expect(cards.map((c) => c.querySelector(".name")?.textContent)).toEqual(["Claude Code", "Керування вікнами", "Розумний дім", "Acme Lights"]);
  expect(document.querySelector(".chips")?.textContent).toContain("Стан сеансу");
  expect(document.querySelector('label[for="plugin-set-hookPort"]')?.textContent).toBe("Локальний порт для хуків");
  // No key is left on the screen, whichever plugin is open.
  for (const card of cards) {
    card.click();
    flushSync();
    expect(document.body.innerHTML).not.toMatch(/plugin\.[a-z-]+\./);
  }
  expect(document.querySelector('label[for="plugin-set-host"]')?.textContent).toBe("Bridge address");
  expect(document.querySelector<HTMLInputElement>("#plugin-set-host")?.placeholder).toBe("10.0.0.2");
});

const LAMPS: PluginManifest = {
  id: "smart-home", name: "Smart Home", version: "1", description: "",
  actions: [
    { id: "scene", name: "Scene", description: "", params: [] },
    { id: "lamp_toggle", name: "Lamp", description: "", supportsEncoder: true, params: [{ key: "deviceId", label: "Lamp", type: "select", optionsFrom: "lights" }] },
    {
      id: "lamp_white", name: "White", description: "", supportsEncoder: true,
      params: [{ key: "deviceId", label: "Lamp", type: "select", optionsFrom: "lights" }, { key: "white", label: "Tone", type: "number", defaultValue: 0, keyOnly: true }],
    },
  ],
  settings: [
    { key: "tuyaOrder", label: "x", type: "password", once: true, managed: true },
    { key: "lights", label: "x", type: "textarea", readOnly: true, managed: true },
  ],
};
const DESK = { value: "bf1", label: "Desk", ip: "10.0.0.2", version: "3.5", source: "tuya", state: "online", can: { dim: true, white: true, colour: true } };

test("a dial takes a plugin action, with the lamp chosen from what the plugin found", async () => {
  const bindings: Record<string, HostAction> = {};
  const ed = {
    t: (key: string) => key,
    pluginText: (text = "") => text,
    page: { pageId: "home", tiles: [] },
    doc: { format: 1, pages: [] },
    plugins: [LAMPS],
    hostBinding: (p: string, k: string) => bindings[`${p}/${k}`] ?? null,
    setHostBinding: (p: string, k: string, a: HostAction) => (bindings[`${p}/${k}`] = a),
    getPluginSettings: async () => ({ lights: JSON.stringify([DESK]) }),
  } as unknown as Editor;
  const show = async () => {
    if (app) void unmount(app);
    app = mount(WidgetEncoderEditor, { target: document.body, props: { ed, tile: { keyId: "k", kind: "TILE_KIND_ENCODER" }, mode: "encoder" } });
    flushSync();
    await new Promise((r) => setTimeout(r));
    flushSync();
  };
  const pick = async (id: string, value: string) => {
    const select = document.querySelector(`#${id}`) as HTMLSelectElement;
    select.value = value;
    select.dispatchEvent(new Event("change", { bubbles: true }));
    await show(); // The stub is not reactive.
  };
  await show();
  await pick("enc-mode", "plugin");
  expect(bindings["home/k"]).toEqual({ kind: "plugin", pluginId: "smart-home", actionId: "lamp_toggle", params: {} });
  expect([...document.querySelectorAll("#host-plugin-action option")].map((o) => (o as HTMLOptionElement).value)).toEqual(["lamp_toggle", "lamp_white"]);
  await pick("plugin-param-deviceId", "bf1");
  await pick("host-plugin-action", "lamp_white");
  expect(bindings["home/k"]).toEqual({ kind: "plugin", pluginId: "smart-home", actionId: "lamp_white", params: { deviceId: "bf1" } });
  expect(document.querySelector("#plugin-param-white")).toBeNull();
  await pick("enc-mode", "volume");
  expect(bindings["home/k"]).toMatchObject({ kind: "encoder", mode: "volume" });
});

test("the lamp wizard gives orders and forgets the access data", async () => {
  const saves: Array<Record<string, unknown>> = [];
  const ed = {
    t: (key: string) => key,
    pluginText: (text = "") => text,
    plugins: [LAMPS],
    pluginsConnected: true,
    refreshPlugins: async () => {},
    screen: {}, editable: true,
    getPluginSettings: async () => ({ lights: JSON.stringify([DESK]), tuyaStatus: "Ready" }),
    savePluginSettings: async (_id: string, data: Record<string, unknown>) => {
      saves.push(data);
      return true;
    },
  } as unknown as Editor;
  app = mount(SmartHomeDialog, { target: document.body, props: { ed, onclose: () => {} } });
  const settle = async () => {
    await new Promise((r) => setTimeout(r, 5));
    flushSync();
  };
  await settle();
  expect((document.querySelector(".lamps input") as HTMLInputElement).value).toBe("Desk");
  const type = (id: string, value: string) => {
    const input = document.querySelector(`#${id}`) as HTMLInputElement;
    input.value = value;
    input.dispatchEvent(new Event("input", { bubbles: true }));
    flushSync();
    return input;
  };
  const click = (text: string) => {
    [...document.querySelectorAll("button")].find((b) => b.textContent!.includes(text))!.click();
    flushSync();
  };
  click("editor.home.add");
  click("editor.home.way.matter");
  type("home-code", " 3497-011-2332 ");
  click("editor.home.add_code");
  await settle();
  expect(saves.splice(0)).toEqual([{ matterPairingCode: "3497-011-2332" }]);
  click("editor.home.back");
  click("editor.home.way.tuya");
  click("editor.lamps.search");
  type("lamp-access-id", " id ");
  const secret = type("lamp-access-secret", "secret");
  click("editor.lamps.fetch.button");
  await settle();
  const orders = saves.map((s) => JSON.parse(String(s.tuyaOrder)));
  expect(orders).toMatchObject([{ do: "search" }, { do: "fetch", accessId: "id", accessSecret: "secret", region: "eu" }]);
  expect(orders.every((o) => typeof o.n === "number")).toBe(true);
  expect(secret.value).toBe("");
});

test("a device's new name reaches its page on every deck, also on one that is not open", async () => {
  const ed = new Editor();
  await ed.init({ language: "en" });
  const mock = ed.mock!;
  const open = mock.decks.find((d) => d.device.deviceId === ed.deviceId)!;
  const other = mock.decks.find((d) => d !== open)!;
  await ed.addSmartHome();
  await ed.flushSave();
  // The other deck has the same pages, as after "Copy from another deck", and one page that only shares the name.
  const twin = JSON.parse(JSON.stringify(ed.doc)) as LayoutDoc;
  twin.pages.push({ pageId: "own", name: "Desk", tiles: [] });
  other.doc = twin;
  mock.hostActions.set(other.device.deviceId, JSON.parse(JSON.stringify(ed.hostActions)));
  await ed.renameDevicePage("bf01", "Desk", "Kitchen");
  const names = (doc: LayoutDoc) => doc.pages.map((p) => p.name);
  expect(names(ed.doc!)).toContain("Kitchen");
  expect(names(ed.doc!)).not.toContain("Desk");
  expect(names(other.doc)).toContain("Kitchen");
  expect(other.doc.pages.filter((p) => p.name === "Desk").map((p) => p.pageId)).toEqual(["own"]);
});

test("the app can open the ready-made pages", async () => {
  const ed = new Editor();
  await ed.init({ language: "en" });
  expect(ed.presetsOpen).toBe(false);
  ed.mock!.emit("presets.open", {});
  await new Promise((r) => setTimeout(r, 5));
  expect(ed.presetsOpen).toBe(true);
});

test("the smart home gets its page, and the main page a tile that opens it and shows how many lamps are on", async () => {
  const ed = new Editor();
  await ed.init({ language: "en" });
  const main = ed.doc!.startPageId || ed.doc!.pages[0]!.pageId!;
  const page = () => ed.doc!.pages.find((p) => p.pageId === main)!;
  const before = page().tiles!.length;
  const pages = ed.doc!.pages.length;
  expect(ed.smartHomeOpen).toBe(false);
  ed.mock!.emit("home.open", {});
  await new Promise((r) => setTimeout(r, 5));
  expect(ed.smartHomeOpen).toBe(true);
  const result = await ed.addSmartHome();
  const added = ed.doc!.pages[pages]!;
  // The mock has two lamps to use; a third was only seen on the network.
  expect(added.tiles!.map((t) => t.label)).toEqual(["Desk", "Shelf", "All off"]);
  const own = ed.doc!.pages[pages + 1]!;
  expect(ed.doc!.pages.slice(pages).map((p) => p.name)).toEqual(["Smart home", "Desk", "Shelf"]);
  expect(ed.hostBinding(own.pageId!, "yellow-1")).toMatchObject({ actionId: "lamp_colour", params: { deviceId: "bf01", colour: "yellow" } });
  expect(own.tiles!.find((t) => t.keyId === "back-1")).toMatchObject({ targetPageId: added.pageId });
  if (result === "added") {
    const tile = page().tiles!.at(-1)!;
    expect(tile).toMatchObject({ kind: "TILE_KIND_FOLDER", targetPageId: added.pageId });
    expect(ed.hostBinding(main, tile.keyId!)).toMatchObject({ actionId: "lamps_page" });
  }
  // Once is enough: neither a second page nor a second tile.
  const once = JSON.stringify(ed.doc);
  expect(await ed.addSmartHome()).toBe("exists");
  expect(JSON.stringify(ed.doc)).toBe(once);
  // A new name reaches the device's page.
  ed.renameDevicePage("bf01", "Desk", "Kitchen");
  expect(ed.doc!.pages[pages + 1]!.name).toBe("Kitchen");
  // A device connected later gets its tile and its page, the others stay.
  const settings = ed.mock!.pluginSettings.get("smart-home")!;
  const lamps = JSON.parse(String(settings.lights));
  settings.lights = JSON.stringify([...lamps, { value: "bf03", label: "Hall", source: "tuya", state: "online", can: { dim: true, white: false, colour: false } }]);
  expect(await ed.addSmartHome()).toBe("extended");
  const list = ed.doc!.pages[pages]!;
  expect(list.tiles!.map((t) => t.label)).toEqual(["Desk", "Shelf", "All off", "Hall"]);
  expect(ed.hostBinding(list.pageId!, list.tiles!.at(-1)!.keyId!)).toMatchObject({ actionId: "lamp_open", params: { deviceId: "bf03" } });
  const hall = ed.doc!.pages.at(-1)!;
  expect([hall.name, hall.tiles!.map((t) => t.keyId)]).toEqual(["Hall", ["brightness-1", "power-1", "back-1"]]);
  expect(hall.tiles!.at(-1)).toMatchObject({ targetPageId: list.pageId });
  expect(await ed.addSmartHome()).toBe("exists");
  // Without the page, and with the main page full, there is no room for the tile, and nothing on it moves.
  ed.deletePage(ed.doc!.pages.findIndex((p) => p.pageId === added.pageId));
  ed.selectPage(ed.doc!.pages.indexOf(page()));
  while (page().tiles!.length < ed.grid.cols * ed.grid.rows && ed.addTile());
  const kept = JSON.stringify(page());
  expect(await ed.addSmartHome()).toBe("full");
  const count = ed.doc!.pages.length;
  expect(await ed.addSmartHome()).toBe("full");
  expect(ed.doc!.pages.length).toBe(count);
  expect(JSON.stringify(page())).toBe(kept);
  expect([result, page().tiles!.length > before]).toEqual(["added", true]);
});
