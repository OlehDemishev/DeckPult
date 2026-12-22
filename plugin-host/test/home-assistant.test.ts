// Home Assistant's lamps beside all others. Its answers have the form its REST documentation gives.
import { afterEach, expect, test } from "vitest";
import { createSmartHomePlugin } from "../../plugins/smart-home/index.js";
import { PluginRuntime } from "../src/host.js";
import type { PluginToHostMessage } from "../src/sdk.js";

let stop: () => unknown = () => {};
afterEach(() => stop());

async function until(what: () => unknown): Promise<void> {
  for (let i = 0; !what(); i++) {
    if (i > 300) throw new Error(`never happened: ${what}`);
    await new Promise((r) => setTimeout(r, 5));
  }
}

const SETTINGS = { haUrl: "http://ha.local:8123", haToken: "SECRET" };

async function plugin(answer: (path: string, body: unknown) => unknown) {
  const settings: Record<string, unknown> = { ...SETTINGS };
  const sent: PluginToHostMessage[] = [];
  const logs: string[] = [];
  const runtime = new PluginRuntime((m) => {
    sent.push(m);
    if (m.event === "saveSettings") Object.assign(settings, m.settings);
  }, (...a: unknown[]) => logs.push(a.map(String).join(" ")));
  runtime.register(createSmartHomePlugin({ haFetch: async (_url, _token, path, _method, body) => answer(path, body) }));
  stop = () => runtime.stopAll();
  await runtime.handleMessage({ event: "registered", language: "en", devices: [], settings: { "smart-home": { ...settings } } });
  const tile = (actionId: string, params: Record<string, unknown>) => ({ deviceId: "dp-1", pageId: "p", keyId: "k", pluginId: "smart-home", actionId, params });
  return {
    runtime, settings, sent, logs, tile,
    list: () => JSON.parse(String(settings.lights ?? "[]")) as Array<Record<string, unknown>>,
    press: (actionId: string, params: Record<string, unknown>) => runtime.handleMessage({ event: "keyDown", ...tile(actionId, params) }),
    shown: () => sent.filter((m) => m.event === "setTile").at(-1),
  };
}

const STATES = [
  { entity_id: "light.sofa", state: "on", attributes: { friendly_name: "Sofa", supported_color_modes: ["color_temp", "hs"], color_mode: "color_temp", brightness: 128, color_temp_kelvin: 2000, min_color_temp_kelvin: 2000, max_color_temp_kelvin: 6500, hs_color: [30, 90] } },
  { entity_id: "light.hall", state: "off", attributes: { friendly_name: "Hall", supported_color_modes: ["brightness"], color_mode: null, brightness: null } },
  { entity_id: "light.attic", state: "unavailable", attributes: { friendly_name: "Attic" } },
  { entity_id: "switch.fridge", state: "on", attributes: {} },
];

test("lists the lamps and what each can do, and commands them", async () => {
  const calls: Array<[string, unknown]> = [];
  const p = await plugin((path, body) => (path === "/api/states" ? STATES : (calls.push([path, body]), [])));
  await until(() => p.list().length === 3);
  expect(p.list()).toEqual([
    { value: "ha:light.sofa", label: "Sofa", source: "ha", state: "online", can: { dim: true, white: true, colour: true, timer: false } },
    { value: "ha:light.hall", label: "Hall", source: "ha", state: "online", can: { dim: true, white: false, colour: false, timer: false } },
    { value: "ha:light.attic", label: "Attic", source: "ha", state: "offline", can: { dim: false, white: false, colour: false, timer: false } },
  ]);
  expect(p.settings.haStatus).toBe("Connected. Lamps: 3");

  const sofa = { deviceId: "ha:light.sofa" };
  await p.runtime.handleMessage({ event: "willAppear", ...p.tile("lamp_toggle", sofa) });
  expect(p.shown()).toMatchObject({ toggleState: true, valueText: "50%" });
  await p.press("lamp_white", { ...sofa, white: 100 });
  await p.press("lamp_colour", { ...sofa, colour: "blue" });
  await p.press("lamp_brightness", { ...sofa, percent: 30 });
  await p.press("lamp_toggle", sofa);
  expect(p.shown()).toMatchObject({ toggleState: false, valueText: "Off" });
  await p.press("lamp_colour", { deviceId: "ha:light.hall", colour: "blue" }); // It has no colours.
  expect(calls).toEqual([
    ["/api/services/light/turn_on", { entity_id: "light.sofa", color_temp_kelvin: 6500 }],
    ["/api/services/light/turn_on", { entity_id: "light.sofa", hs_color: [225, 100] }],
    ["/api/services/light/turn_on", { entity_id: "light.sofa", brightness_pct: 30 }],
    ["/api/services/light/turn_off", { entity_id: "light.sofa" }],
  ]);
});

test("says what is wrong, without the token", async () => {
  let failure = "Home Assistant HTTP 401";
  const p = await plugin(() => { throw new Error(failure); });
  await until(() => String(p.settings.haStatus).startsWith("Home Assistant refused the token"));
  failure = "fetch failed: SECRET";
  p.settings.haUrl = "http://other.local";
  await p.runtime.handleMessage({ event: "settingsChanged", pluginId: "smart-home", settings: { ...p.settings } });
  await until(() => String(p.settings.haStatus).startsWith("Home Assistant does not answer"));
  expect(p.logs.join()).not.toContain("SECRET");
});
