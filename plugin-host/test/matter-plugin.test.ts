// The way of the user: pairing code into the plugin settings, node id into a tile, press.
import { afterEach, expect, test } from "vitest";
import { createSmartHomePlugin } from "../../plugins/smart-home/index.js";
import { PluginRuntime } from "../src/host.js";
import type { MatterController, MatterState } from "../src/matter.js";
import { createMatterController } from "../src/matter-controller.js";
import type { PluginToHostMessage, TileUpdatePayload } from "../src/sdk.js";
import { CATALOGS } from "../src/text.js";
import { hueToXy, xyToHue } from "../src/colour.js";
import { simulatedColourLamp, simulatedDevice, simulatedNetwork } from "./matter-device.js";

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
  expect(sent).toEqual([55, 65]);
  expect(a.tiles.get("1")).toMatchObject({ valueText: "65%", progress: 0.65 });
  await turn("1", -13);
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

test.each([true, false])("a colour lamp behaves as any lamp: hue and saturation %s", async (hueToo) => {
  const net = simulatedNetwork();
  const lamp = await simulatedColourLamp(net.device(1), "Hue lamp", hueToo);
  cleanup.push(lamp.close);
  const network = net.deckpult();
  const a = app({ openMatter: (o) => createMatterController({ ...o, network }) });
  await a.start("en");
  a.save({ matterPairingCode: lamp.codes.manualPairingCode });
  const list = () => JSON.parse(String(a.stored.lights ?? "[]")) as Array<Record<string, unknown>>;
  await until(() => list().length === 1);
  expect(list()[0]).toMatchObject({ value: "matter:1/1", label: "Hue lamp", source: "matter", state: "online", can: { dim: true, white: true, colour: true } });

  const press = (actionId: string, params: Record<string, unknown>) =>
    a.send({ event: "keyDown", ...a.tile(actionId, { deviceId: "matter:1/1", ...params }), actionId });
  await a.send({ event: "willAppear", ...a.tile("dial", { deviceId: "last" }), actionId: "lamp_colour" });
  await press("lamp_colour", { colour: "blue" });
  expect(a.tiles.get("dial")).toMatchObject({ label: "Hue lamp", valueText: "Blue", toggleState: true });
  expect(lamp.colour().colorMode).toBe(hueToo ? 0 : 1);
  await press("lamp_white", { white: 100 });
  expect(lamp.colour()).toMatchObject({ colorMode: 2, colorTemperatureMireds: 153 });
  expect(a.tiles.get("dial")).toMatchObject({ valueText: "Colour" });
  await press("lamp_brightness", { percent: 50 });
  await press("lamp_toggle", {});
  expect(a.tiles.get("dial")).toMatchObject({ valueText: "Off", toggleState: false });

  a.save({ homeOrder: JSON.stringify({ do: "rename", id: "matter:1/1", name: "Shelf", n: 1 }) });
  await until(() => list()[0]?.label === "Shelf");
  a.save({ homeOrder: JSON.stringify({ do: "remove", id: "matter:1/1", n: 2 }) });
  await until(() => list().length === 0);
});

test("hues survive the way through xy", () => {
  for (let hue = 0; hue < 360; hue += 5) expect(Math.abs(xyToHue(...hueToXy(hue)) - hue) % 359).toBeLessThanOrEqual(1);
});

test("taking one lamp of a bridge out of the list keeps the others; the last one takes the bridge along", async () => {
  const removed: string[] = [];
  const controller = {
    devices: () => (removed.length ? [] : [2, 3].map((endpoint) => ({ nodeId: "1", endpoint, name: `Lamp ${endpoint}`, dimmable: true }))),
    state: () => ({ on: true, percent: 50 }),
    remove: async (nodeId: string) => void removed.push(nodeId),
    close: async () => {},
  } as unknown as MatterController;
  const a = app({ openMatter: async () => controller }, { _matter: "{}" });
  await a.start("en");
  const names = () => (JSON.parse(String(a.stored.lights ?? "[]")) as Array<{ label: string }>).map((l) => l.label);
  await until(() => names().length === 2);
  a.save({ homeOrder: JSON.stringify({ do: "remove", id: "matter:1/2", n: 1 }) });
  await until(() => names().length === 1);
  expect([names(), removed]).toEqual([["Lamp 3"], []]);
  a.save({ homeOrder: JSON.stringify({ do: "remove", id: "matter:1/3", n: 2 }) });
  await until(() => removed.length === 1 && names().length === 0);
});
