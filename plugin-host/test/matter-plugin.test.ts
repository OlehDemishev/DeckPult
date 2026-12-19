// The way of the user: pairing code into the plugin settings, node id into a tile, press.
import { afterEach, expect, test } from "vitest";
import { createSmartHomePlugin } from "../../plugins/smart-home/index.js";
import { PluginRuntime } from "../src/host.js";
import type { MatterController, MatterState } from "../src/matter.js";
import { createMatterController } from "../src/matter-controller.js";
import type { PluginToHostMessage, TileUpdatePayload } from "../src/sdk.js";
import { CATALOGS } from "../src/text.js";
import { simulatedDevice, simulatedNetwork } from "./matter-device.js";

let cleanup: Array<() => unknown> = [];
afterEach(async () => {
  for (const c of cleanup.reverse()) await c();
  cleanup = [];
});

async function until<T>(get: () => T | undefined | false): Promise<T> {
  for (let i = 0; i < 400; i++) {
    const v = get();
    if (v) return v;
    await new Promise((r) => setTimeout(r, 10));
  }
  throw new Error(`did not happen: ${get}`);
}

/** The plugin and what the app does for it: settings are merged, stored and sent back. */
function app(openMatter: Parameters<typeof createSmartHomePlugin>[0], stored: Record<string, unknown> = {}) {
  const tiles = new Map<string, TileUpdatePayload>();
  const logs: string[] = [];
  const runtime = new PluginRuntime((m: PluginToHostMessage) => {
    if (m.event === "setTile") tiles.set(m.keyId, { ...tiles.get(m.keyId), ...m });
    if (m.event === "saveSettings") save(m.settings);
  }, (_id, _level, message) => logs.push(message));
  const save = (changes: Record<string, unknown>) => {
    Object.assign(stored, changes);
    const settings = { ...stored };
    queueMicrotask(() => void runtime.handleMessage({ event: "settingsChanged", pluginId: "smart-home", settings }));
  };
  runtime.register(createSmartHomePlugin(openMatter));
  cleanup.push(() => runtime.stopAll());
  const tile = (keyId: string, params: Record<string, unknown>) =>
    ({ deviceId: "dp-1", pageId: "p", keyId, pluginId: "smart-home", actionId: "matter_toggle", params });
  return {
    stored, tiles, logs, save, tile,
    start: (language?: string) => runtime.handleMessage({ event: "registered", language, devices: [], settings: { "smart-home": { ...stored } } }),
    send: runtime.handleMessage.bind(runtime),
  };
}

test("add a device in the settings, switch it from a tile, find it again after a restart, remove it", async () => {
  const net = simulatedNetwork();
  const plug = await simulatedDevice(net.device(1), "Desk plug");
  cleanup.push(plug.close);
  const network = net.deckpult();
  const driver = { openMatter: (o: Parameters<typeof createMatterController>[0]) => createMatterController({ ...o, network }) };

  const first = app(driver);
  await first.start();
  const code = plug.codes.manualPairingCode;
  first.save({ matterPairingCode: code, haUrl: "http://ha.local" });
  await until(() => first.stored.matterStatus === "Added: Desk plug");
  expect(first.stored).toMatchObject({ matterPairingCode: "", matterDevices: "1 / 1  Desk plug", haUrl: "http://ha.local" });

  const tile = first.tile("k", { nodeId: "1", endpoint: 1 });
  await first.send({ event: "willAppear", ...tile });
  expect(first.tiles.get("k")).toMatchObject({ toggleState: false, valueText: "Off" });
  await first.send({ event: "keyDown", ...tile });
  expect(plug.isOn()).toBe(true);
  expect(first.tiles.get("k")).toMatchObject({ toggleState: true, valueText: "On" });
  await plug.press(false);
  await until(() => first.tiles.get("k")?.valueText === "Off");

  // Keys are in the private setting only: not in the fields of the editor, tiles or log.
  expect(String(first.stored._matter)).toMatch(/private/i);
  const { _matter, ...visible } = first.stored;
  expect(JSON.stringify([visible, [...first.tiles.values()], first.logs])).not.toMatch(new RegExp(`private|${code}`, "i"));

  for (const c of cleanup.splice(1)) await c();
  const second = app(driver, { ...first.stored });
  await second.start();
  await second.send({ event: "keyDown", ...tile });
  expect(plug.isOn()).toBe(true);

  second.save({ matterRemove: "1" });
  await until(() => second.stored.matterStatus === "The device was removed.");
  expect(second.stored).toMatchObject({ matterRemove: "", matterDevices: "" });
  expect(plug.fabrics()).toBe(0);
  await second.send({ event: "keyDown", ...tile });
  expect(second.tiles.get("k")?.valueText).toBe("No answer");
});

test("Matter is not loaded before it is used; a failed order says so and can be repeated", async () => {
  let opened = 0;
  const a = app({ openMatter: async () => { opened += 1; throw new Error("no network"); } });
  await a.start();
  const tile = a.tile("k", { nodeId: "1" });
  await a.send({ event: "willAppear", ...tile });
  await a.send({ event: "keyDown", ...tile });
  expect(opened).toBe(0);
  for (const n of [1, 2]) {
    a.save({ matterPairingCode: "34970112332" });
    await until(() => opened === n && String(a.stored.matterStatus).startsWith("The device was not added"));
    expect(a.stored.matterPairingCode).toBe("");
  }
});

test("a quick turn of the encoder sends where it ended up, and a plug ignores it", async () => {
  const sent: number[] = [];
  let state: MatterState = { on: true, percent: 50 };
  const controller = {
    devices: () => [],
    state: (nodeId: string) => (nodeId === "1" ? state : { on: true }),
    setLevel: async (_n: string, _e: number, percent: number) => {
      sent.push(percent);
      await new Promise((r) => setTimeout(r, 20));
      return (state = { on: percent > 0, percent });
    },
    close: async () => {},
  } as unknown as MatterController;
  const a = app({ openMatter: async () => controller }, { _matter: "{}" });
  await a.start();
  const turn = (nodeId: string, delta: number) =>
    a.send({ event: "encoder", ...a.tile(nodeId, { nodeId }), delta, layer: 0, pressed: false });
  await Promise.all([turn("1", 1), turn("1", 1), turn("1", 1), turn("2", 1)]);
  expect(sent).toEqual([60, 80]);
  expect(a.tiles.get("1")).toMatchObject({ valueText: "80%", progress: 0.8 });
  await turn("1", -9);
  expect(a.tiles.get("1")).toMatchObject({ toggleState: false, valueText: "Off", progress: 0 });
});

test("what it tells the user is in the app's language", async () => {
  const plugin = app({ openMatter: async () => { throw new Error("no network"); } }, { _matter: "{}" });
  await plugin.start("uk");
  const tile = plugin.tile("k", { nodeId: "1" });
  await plugin.send({ event: "willAppear", ...tile });
  await plugin.send({ event: "keyDown", ...tile });
  expect(plugin.tiles.get("k")?.valueText).toBe(CATALOGS.uk["plugin.smart-home.tile.no_answer"]);
  plugin.save({ matterPairingCode: "123" });
  await until(() => plugin.stored.matterStatus === CATALOGS.uk["plugin.smart-home.matter.add_failed"]);
});
