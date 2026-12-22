// Tuya lamps (D-067) against simulated ones on real sockets of this computer.
import { createHash } from "node:crypto";
import { createSocket } from "node:dgram";
import { afterEach, describe, expect, test } from "vitest";
import { createSmartHomePlugin } from "../../plugins/smart-home/index.js";
import { Lamp, rgb, tileColour } from "../../plugins/smart-home/lamp.js";
import { fetchTuyaKeys, signRequest, TuyaCloudError, type CloudDevice } from "../../plugins/smart-home/tuya-cloud.js";
import { openTuya } from "../../plugins/smart-home/tuya-connection.js";
import { discoverTuya } from "../../plugins/smart-home/tuya-discovery.js";
import { CMD, decodeFrame, encodeFrame, FrameReader, readAnnouncement, TUYA_VERSIONS, type Announcement, type TuyaVersion } from "../../plugins/smart-home/tuya-protocol.js";
import type { ListedLight } from "../../plugins/smart-home/home.js";
import type { TuyaDriver } from "../../plugins/smart-home/tuya.js";
import { PluginRuntime } from "../src/host.js";
import type { PluginToHostMessage } from "../src/sdk.js";
import { announcement, SimulatedLamp } from "./tuya-lamp.js";

const KEY = "0123456789abcdef";
const COLOUR_LAMP = { "20": false, "21": "white", "22": 505, "23": 0, "24": "00f003e803e8" };
const UDP_KEY = createHash("md5").update("yGAdlopoPVldABfn").digest();

const cleanUp: Array<() => unknown> = [];
afterEach(async () => {
  for (const f of cleanUp.splice(0).reverse()) await f();
});

async function until(what: () => unknown, ms = 4000): Promise<void> {
  const end = Date.now() + ms;
  while (!what()) {
    if (Date.now() > end) throw new Error(`never happened: ${what}`);
    await new Promise((r) => setTimeout(r, 5));
  }
}

async function lampOn(version: TuyaVersion, dps: Record<string, unknown> = COLOUR_LAMP, key = KEY) {
  const lamp = new SimulatedLamp(version, key, { ...dps });
  const port = await lamp.start();
  cleanUp.push(() => lamp.stop());
  return { lamp, port };
}

describe("protocol", () => {
  // Made with tinytuya 1.20.0, sequence number 7, so that this is not checked against itself only.
  const golden: Record<TuyaVersion, string> = {
    "3.3": "000055aa000000070000000700000037332e330000000000000000000000006c43740537c46421392c83bfa222a5ee31836d84bd28cb4b20619eb84882ca2a9cdfef870000aa55",
    "3.4": "000055aa000000070000000d000000544490b05d74be9368c24a038cbaeded8e7dafb7b4370dab264878a7dbed69289164215f365b0dad6b2ac8fab15b1d40bdb09e8c4db15e2c437608fe616eebc87eaa90e019cdaefe768a38b8831e9312e80000aa55",
    "3.5": "000066990000000000070000000d0000003eec12bf162a5819d175e750ded7b6c49f05ee836232019abe770ef75bc24f6990a5afff7748fe246b498332ce01fd440ac1776c5c07d1c955a48704f18dd500009966",
  };
  test.each(TUYA_VERSIONS)("reads what another program writes, and writes the same (%s)", (version) => {
    const bytes = Buffer.from(golden[version], "hex");
    const [frame] = new FrameReader().push(bytes);
    expect(frame).toMatchObject({ seq: 7, cmd: version === "3.3" ? CMD.control : CMD.controlNew });
    expect(decodeFrame(version, Buffer.from(KEY), frame!).payload.toString()).toBe('{"dps":{"20":true}}');
    const own = encodeFrame(version, Buffer.from(KEY), 7, frame!.cmd, '{"dps":{"20":true}}');
    if (version === "3.5") expect(own).toHaveLength(bytes.length); // A random IV makes each one different.
    else expect(own.toString("hex")).toBe(golden[version]);
  });

  test("finds the frames in a stream cut anywhere, with noise between them", () => {
    const frames = TUYA_VERSIONS.map((v) => Buffer.from(golden[v], "hex"));
    const stream = Buffer.concat([Buffer.from("0000"), frames[0]!, Buffer.from("noise"), frames[1]!, frames[2]!]);
    for (const size of [1, 7, 1000]) {
      const reader = new FrameReader();
      const found = [];
      for (let i = 0; i < stream.length; i += size) found.push(...reader.push(stream.subarray(i, i + size)));
      expect(found.map((f) => f.bytes)).toEqual(frames);
    }
  });

  test("refuses a frame that was changed on the way", () => {
    for (const version of TUYA_VERSIONS) {
      const bytes = Buffer.from(golden[version], "hex");
      bytes[40]! ^= 1;
      expect(() => decodeFrame(version, Buffer.from(KEY), new FrameReader().push(bytes)[0]!)).toThrow();
    }
  });
});

describe("connection", () => {
  test.each(TUYA_VERSIONS)("asks, switches and hears of changes made elsewhere (%s)", async (version) => {
    const { lamp, port } = await lampOn(version);
    const heard: unknown[] = [];
    const c = await openTuya({ id: "bf1", ip: "127.0.0.1", localKey: KEY, version, port }, { onDps: (d) => heard.push(d), onClose: () => heard.push("closed") }, { heartbeatMs: 100 });
    cleanUp.push(() => c.close());
    expect(await c.query()).toEqual(COLOUR_LAMP);
    await Promise.all([c.set({ "20": true }), c.set({ "22": 1000 })]);
    expect(lamp.sets).toEqual([{ "20": true }, { "22": 1000 }]);
    lamp.change({ "22": 10 });
    await until(() => heard.some((d) => (d as Record<string, unknown>)["22"] === 10));
    await until(() => lamp.heartbeats > 1);
    lamp.silent = true;
    await until(() => heard.at(-1) === "closed");
  });

  test.each(TUYA_VERSIONS)("tells a wrong key from a lamp that is away (%s)", async (version) => {
    const { port } = await lampOn(version);
    const open = async (localKey: string, to: number) => {
      const c = await openTuya({ id: "bf1", ip: "127.0.0.1", localKey, version, port: to }, { onDps: () => {}, onClose: () => {} }, { answerMs: 200 });
      await c.query();
    };
    await expect(open("fedcba9876543210", port)).rejects.toMatchObject({ problem: "wrong_key" });
    await expect(open(KEY, 1)).rejects.toMatchObject({ problem: "unreachable" });
  });

  test("names the data points for a 3.3 device that refuses the normal query", async () => {
    const { lamp, port } = await lampOn("3.3");
    lamp.picky = true;
    const c = await openTuya({ id: "bf1", ip: "127.0.0.1", localKey: KEY, version: "3.3", port }, { onDps: () => {}, onClose: () => {} });
    cleanUp.push(() => c.close());
    expect(await c.query()).toEqual(COLOUR_LAMP);
    expect(await c.query()).toEqual(COLOUR_LAMP);
  });
});

describe("what a lamp can do", () => {
  const lampWith = (dps: Record<string, unknown>) => {
    const lamp = new Lamp();
    lamp.report(dps);
    return lamp;
  };

  test("newer lamps", () => {
    const lamp = lampWith({ ...COLOUR_LAMP, "20": true });
    expect(lamp.state).toEqual({ on: true, percent: 51, white: 0, colour: { hue: 240, saturation: 100 }, coloured: false });
    expect(lamp.brightness(100)).toEqual({ "20": true, "22": 1000 });
    expect(lamp.brightness(1)).toEqual({ "20": true, "22": 10 });
    expect(lamp.white(100, 100)).toEqual({ "20": true, "21": "white", "22": 1000, "23": 1000 });
    expect(lamp.colour(120, 100, 50)).toEqual({ "20": true, "21": "colour", "24": "007803e801f4" });
    lamp.report({ "21": "colour", "24": "007803e801f4" });
    expect(lamp.state).toMatchObject({ percent: 50, coloured: true });
    expect(lamp.brightness(80)).toEqual({ "20": true, "24": "007803e80320" }); // A colour stays a colour.
  });

  test("older lamps, dimmers and sockets", () => {
    const old = lampWith({ "1": true, "2": "white", "3": 255, "4": 0, "5": "ff00000000ffff" });
    expect(old.state).toMatchObject({ on: true, percent: 100, white: 0 });
    expect(old.colour(240, 100, 100)).toEqual({ "1": true, "2": "colour", "5": "0000ff00f0ffff" });
    expect(lampWith({ "1": true, "2": 25 }).state).toEqual({ on: true, percent: 1, coloured: false });
    const socket = lampWith({ "1": false, "9": 0 });
    expect(socket.state).toEqual({ on: false, coloured: false });
    expect(socket.brightness(50)).toBeNull();
    expect(socket.power(true)).toEqual({ "1": true });
    expect(lampWith({ "101": "x" }).state).toBeNull();
  });

  test("tile colours follow the light", () => {
    expect(rgb(0, 100, 100)).toBe(0xff0000);
    expect(rgb(240, 100, 100)).toBe(0x0000ff);
    expect(tileColour({ on: false, coloured: false })).toBe(0);
    expect(tileColour({ on: true, coloured: false, white: 0 })).not.toBe(tileColour({ on: true, coloured: false, white: 100 }));
  });
});

test("finds devices that announce themselves, and calls the others", async () => {
  for (const v of TUYA_VERSIONS) expect(readAnnouncement(announcement(v, "bf1", "10.0.0.5", UDP_KEY))).toEqual({ id: "bf1", ip: "10.0.0.5", version: v });
  expect(readAnnouncement(Buffer.from("M-SEARCH * HTTP/1.1"))).toBeNull();

  const device = createSocket("udp4");
  await new Promise<void>((r) => device.bind(0, "127.0.0.1", r));
  cleanUp.push(() => device.close());
  const found: Announcement[] = [];
  const port = 40000 + Math.floor(Math.random() * 20000);
  const discovery = discoverTuya((a) => found.push(a), () => {}, { ports: [port], networks: () => [{ own: "127.0.0.1", broadcast: "127.0.0.1" }] });
  cleanUp.push(() => discovery.close());
  await until(() => {
    device.send(announcement("3.4", "bf1", "10.0.0.5", UDP_KEY), port, "127.0.0.1");
    return found.length > 0;
  });
  expect(found[0]).toEqual({ id: "bf1", ip: "127.0.0.1", version: "3.4" });
  discovery.call(); // Hears itself, and does not take that for a device.
  await new Promise((r) => setTimeout(r, 30));
  expect(found.every((a) => a.id === "bf1")).toBe(true);
});

describe("keys from Tuya", () => {
  const access = { accessId: "id", accessSecret: "secret", region: "eu" as const };

  test("reads every page, signs before encoding, and leaves out devices without a key", async () => {
    const urls: string[] = [];
    const pages = [
      { result: { access_token: "tok" } },
      { result: { devices: [{ id: "bf1", name: "Desk", local_key: KEY }, { id: "bf2", name: "Hub" }], has_more: true, last_row_key: "a=b" } },
      { result: { devices: [{ id: "bf3", name: "Shelf", local_key: KEY }], has_more: false } },
    ];
    const devices = await fetchTuyaKeys(access, async (url, init) => {
      urls.push(url);
      if (urls.length === 3) expect(init.headers.sign).toBe(signRequest(access, "/v1.0/iot-01/associated-users/devices?last_row_key=a=b&size=50", "tok", 5));
      return { json: async () => ({ success: true, ...pages[urls.length - 1] }) };
    }, () => 5);
    expect(devices).toEqual([{ id: "bf1", name: "Desk", localKey: KEY }, { id: "bf3", name: "Shelf", localKey: KEY }]);
    expect(urls[2]).toBe("https://openapi.tuyaeu.com/v1.0/iot-01/associated-users/devices?last_row_key=a%3Db&size=50");
  });

  test("says what is wrong without quoting the request", async () => {
    const answer = (code: number) => fetchTuyaKeys(access, async () => ({ json: async () => ({ success: false, code, msg: "secret" }) }));
    await expect(answer(1004)).rejects.toMatchObject({ problem: "wrong_access" });
    await expect(answer(28841002)).rejects.toMatchObject({ problem: "no_permission" });
    const offline = fetchTuyaKeys(access, async () => { throw new Error("secret"); });
    await expect(offline).rejects.toThrow(new TuyaCloudError("offline"));
  });
});

// ---- The plugin ----------------------------------------------------------------------------------------------------

async function plugin(ports: Record<string, number>, known: Array<Record<string, string>> | null, fetchKeys: () => Promise<CloudDevice[]> = async () => []) {
  const sent: PluginToHostMessage[] = [];
  const logs: string[] = [];
  const settings: Record<string, unknown> = known ? { _tuya: JSON.stringify(known) } : {};
  let announce: (a: Announcement) => void = () => {};
  let calls = 0;
  const driver: TuyaDriver = {
    open: (to, on) => openTuya({ ...to, port: ports[to.id] ?? 1 }, on, { answerMs: 300 }),
    discover: (onFound) => ((announce = onFound), { call: () => void calls++, close: () => {} }),
    fetchKeys,
    searchMs: 200,
    retryMs: 20,
  };
  const runtime = new PluginRuntime((m) => {
    sent.push(m);
    if (m.event === "saveSettings") {
      Object.assign(settings, m.settings);
      // Like the app, which tells the plugin of its own changes too.
      queueMicrotask(() => void runtime.handleMessage({ event: "settingsChanged", pluginId: "smart-home", settings: { ...settings } }));
    }
  }, (...args: unknown[]) => logs.push(args.map(String).join(" ")));
  runtime.register(createSmartHomePlugin({ tuya: driver }));
  await runtime.handleMessage({ event: "registered", language: "en", devices: [], settings: { "smart-home": { ...settings } } });
  cleanUp.push(() => runtime.stopAll());
  const tile = (actionId: string, params: Record<string, unknown> = {}, keyId = actionId) => ({ deviceId: "dp-1", pageId: "home", keyId, pluginId: "smart-home", actionId, params });
  return {
    runtime, sent, settings, logs, tile,
    calls: () => calls,
    announce: (a: Announcement) => announce(a),
    appear: (actionId: string, params?: Record<string, unknown>) => runtime.handleMessage({ event: "willAppear", ...tile(actionId, params) }),
    press: (actionId: string, params?: Record<string, unknown>) => runtime.handleMessage({ event: "keyDown", ...tile(actionId, params) }),
    turn: (actionId: string, delta: number, params?: Record<string, unknown>, pressed = false) => runtime.handleMessage({ event: "encoder", delta, layer: 0, pressed, ...tile(actionId, params) }),
    order: (order: Record<string, unknown>) => {
      settings.tuyaOrder = JSON.stringify(order);
      return runtime.handleMessage({ event: "settingsChanged", pluginId: "smart-home", settings: { ...settings } });
    },
    homeOrder: (order: Record<string, unknown>) => {
      settings.homeOrder = JSON.stringify(order);
      return runtime.handleMessage({ event: "settingsChanged", pluginId: "smart-home", settings: { ...settings } });
    },
    lamps: () => JSON.parse(String(settings.lights ?? "[]")) as ListedLight[],
    shown: (keyId: string) => sent.filter((m) => m.event === "setTile" && m.keyId === keyId).at(-1) as Extract<PluginToHostMessage, { event: "setTile" }> | undefined,
  };
}

const KNOWN = (id: string, version = "") => ({ id, name: id === "bf1" ? "Desk" : "Shelf", key: KEY, ip: "127.0.0.1", version });

describe("tiles", () => {
  test.each(TUYA_VERSIONS)("show the lamp's own state and switch it, version found by trying (%s)", async (version) => {
    const { lamp, port } = await lampOn(version, { ...COLOUR_LAMP, "20": true });
    const p = await plugin({ bf1: port }, [KNOWN("bf1")]);
    await p.appear("lamp_toggle", { deviceId: "bf1" });
    await until(() => p.shown("lamp_toggle")?.valueText === "51%");
    expect(p.shown("lamp_toggle")).toMatchObject({ toggleState: true });
    expect(p.lamps()).toEqual([{ value: "bf1", label: "Desk", source: "tuya", state: "online", can: { dim: true, white: true, colour: true, timer: false } }]);
    await until(() => JSON.parse(String(p.settings._tuya))[0].version === version);

    await p.press("lamp_toggle", { deviceId: "bf1" }); // It was on, which a remembered state would not know.
    expect(lamp.sets).toEqual([{ "20": false }]);
    expect(p.shown("lamp_toggle")).toMatchObject({ toggleState: false, valueText: "Off", bgColor: 0 });

    lamp.change({ "20": true, "22": 1000 }); // In the phone app.
    await until(() => p.shown("lamp_toggle")?.valueText === "100%");

    await p.press("lamp_colour", { deviceId: "bf1", colour: "green" });
    expect(lamp.dps).toMatchObject({ "21": "colour", "24": "007803e803e8" });
    await p.press("lamp_white", { deviceId: "bf1", white: 100 });
    expect(lamp.dps).toMatchObject({ "21": "white", "23": 1000 });
    await p.press("lamp_brightness", { deviceId: "bf1", percent: 1 });
    expect(lamp.dps).toMatchObject({ "22": 10 });
  });

  test("a dial dims, sends only where a quick turn ends, and a tap switches", async () => {
    const { lamp, port } = await lampOn("3.4", { ...COLOUR_LAMP, "20": true, "22": 505 });
    const p = await plugin({ bf1: port }, [KNOWN("bf1", "3.4")]);
    await p.appear("lamp_brightness", { deviceId: "bf1" });
    await until(() => p.lamps()[0]?.state === "online");
    await Promise.all(Array.from({ length: 6 }, () => p.turn("lamp_brightness", 1, { deviceId: "bf1" })));
    await until(() => p.shown("lamp_brightness")?.valueText === "81%");
    expect(lamp.sets.length).toBeLessThan(4);
    await p.turn("lamp_brightness", -20, { deviceId: "bf1" });
    expect(lamp.dps["20"]).toBe(false);
    await p.turn("lamp_brightness", 0, { deviceId: "bf1" }, true);
    expect(lamp.dps["20"]).toBe(true);
    await p.turn("lamp_colour", 3, { deviceId: "bf1" });
    expect(lamp.dps["24"]).toMatch(/^0036/); // The bar of a white lamp is empty: 3 × 18° from there.
    await p.turn("lamp_colour", 30, { deviceId: "bf1" });
    expect(lamp.dps["24"]).toMatch(/^0167/); // The end of the bar, not round to red again.
  });

  test("a key for one setting keeps its look and tells whether the lamp is at it", async () => {
    const { lamp, port } = await lampOn("3.4", { ...COLOUR_LAMP, "20": true });
    const p = await plugin({ bf1: port }, [KNOWN("bf1", "3.4")]);
    await p.runtime.handleMessage({ event: "willAppear", ...p.tile("lamp_white", { deviceId: "bf1", white: 0 }, "warm") });
    await p.runtime.handleMessage({ event: "willAppear", ...p.tile("lamp_colour", { deviceId: "bf1", colour: "blue" }, "blue") });
    await until(() => p.shown("warm")?.toggleState === true);
    expect(p.shown("warm")).toMatchObject({ valueText: "" });
    expect(p.shown("warm")).not.toHaveProperty("bgColor");
    await p.appear("lamp_white", { deviceId: "bf1", sayWhite: true });
    const white = p.shown("lamp_white")!;
    expect(white).toMatchObject({ valueText: "Warm white" });
    lamp.change({ "21": "colour", "24": "00e103e803e8" });
    await until(() => p.shown("blue")?.toggleState === true);
    expect(p.shown("warm")).toMatchObject({ toggleState: false });
    expect(p.shown("lamp_white")).toMatchObject({ valueText: "White", bgColor: white.bgColor, progress: 0 }); // It still looks white.
  });

  test("all lamps off leaves sockets alone", async () => {
    const a = await lampOn("3.3", { ...COLOUR_LAMP, "20": true });
    const b = await lampOn("3.5", { ...COLOUR_LAMP, "20": true });
    const socket = await lampOn("3.3", { "1": true, "9": 0 });
    const p = await plugin({ bf1: a.port, bf2: b.port, bf3: socket.port }, [KNOWN("bf1"), KNOWN("bf2"), KNOWN("bf3")]);
    await p.appear("lamps_off");
    await until(() => p.shown("lamps_off")?.valueText === "2 on");
    await p.press("lamps_off");
    expect([a.lamp.dps["20"], b.lamp.dps["20"], socket.lamp.dps["1"]]).toEqual([false, false, true]);
    expect(p.shown("lamps_off")).toMatchObject({ valueText: "Off", toggleState: false });
  });

  test("tiles for the lamp used last follow it, each deck on its own", async () => {
    const a = await lampOn("3.4", { ...COLOUR_LAMP, "20": true });
    const b = await lampOn("3.4", { ...COLOUR_LAMP, "20": true });
    const p = await plugin({ bf1: a.port, bf2: b.port }, [KNOWN("bf1", "3.4"), KNOWN("bf2", "3.4")]);
    const last = { deviceId: "last" };
    await p.appear("lamp_white", last);
    await p.runtime.handleMessage({ event: "willAppear", ...p.tile("lamp_colour", last, "other"), deviceId: "dp-2" });
    await until(() => p.lamps().every((l) => l.state === "online"));
    expect(p.shown("lamp_white")).toMatchObject({ label: "Desk", valueText: "Warm" }); // None used yet: the first.
    await p.press("lamp_toggle", { deviceId: "bf2" });
    expect(p.shown("lamp_white")).toMatchObject({ label: "Shelf", valueText: "Off" });
    expect(p.shown("other")).toMatchObject({ deviceId: "dp-2", label: "Desk" });
    await p.press("lamp_colour", { ...last, colour: "purple" });
    expect([a.lamp.sets.length, b.lamp.dps["24"]]).toEqual([0, "011303e801fe"]);
    expect(p.shown("lamp_white")).toMatchObject({ label: "Shelf", valueText: "White", progress: 0 });
    await p.turn("lamp_white", 0, last, true);
    expect(b.lamp.dps["20"]).toBe(false);
  });

  test("a device's tile opens its page, switches when held, and has the device's name", async () => {
    const { lamp, port } = await lampOn("3.4", { ...COLOUR_LAMP, "20": true });
    const p = await plugin({ bf1: port }, [KNOWN("bf1", "3.4")]);
    const send = (event: "willAppear" | "keyDown" | "keyLong" | "keyUp", pageId = "home", actionId = "lamp_open") =>
      p.runtime.handleMessage({ event, ...p.tile(actionId, { deviceId: "bf1" }), pageId });
    const opened = () => p.sent.filter((m) => m.event === "switchPage");
    await send("willAppear");
    await until(() => p.shown("lamp_open")?.valueText === "On");
    expect(p.shown("lamp_open")).toMatchObject({ label: "Desk", toggleState: true });
    // One tile elsewhere is not its page; the page with most of its tiles is.
    await send("willAppear", "main", "lamp_toggle");
    await send("willAppear", "desk", "lamp_brightness");
    await send("willAppear", "desk", "lamp_toggle");
    // Its colours are more tiles still, but not where it is switched.
    for (const colour of ["red", "green", "blue"]) await p.runtime.handleMessage({ event: "willAppear", ...p.tile("lamp_colour", { deviceId: "bf1", colour }, colour), pageId: "colours" });
    await send("keyDown");
    expect(opened()).toEqual([]);
    await send("keyUp");
    expect(opened()).toEqual([{ event: "switchPage", deviceId: "dp-1", pageId: "desk" }]);
    expect(lamp.sets).toEqual([]);
    await send("keyDown");
    await send("keyLong");
    await send("keyUp");
    expect(lamp.sets).toEqual([{ "20": false }]);
    expect(opened()).toHaveLength(1);
    expect(p.shown("lamp_open")).toMatchObject({ valueText: "Off" });
    await p.homeOrder({ do: "rename", id: "bf1", name: "Kitchen", n: 1 });
    await until(() => p.shown("lamp_open")?.label === "Kitchen");
  });

  test("the lamp's own timer", async () => {
    const { lamp, port } = await lampOn("3.4", { ...COLOUR_LAMP, "20": true, "26": 0 });
    const plain = await lampOn("3.4", COLOUR_LAMP);
    const p = await plugin({ bf1: port, bf2: plain.port }, [KNOWN("bf1", "3.4"), KNOWN("bf2", "3.4")]);
    await p.appear("lamp_timer", { deviceId: "bf1" });
    await until(() => p.lamps().every((l) => l.state === "online"));
    expect(p.lamps().map((l) => l.can.timer)).toEqual([true, false]);
    expect(p.shown("lamp_timer")).toMatchObject({ valueText: "0 min", progress: 0, toggleState: false });
    await p.turn("lamp_timer", 0, { deviceId: "bf1" }, true);
    expect(lamp.sets.at(-1)).toEqual({ "20": true, "26": 1800 });
    expect(p.shown("lamp_timer")).toMatchObject({ valueText: "30 min", progress: 0.3, toggleState: true });
    await p.turn("lamp_timer", 3, { deviceId: "bf1" });
    expect(lamp.dps["26"]).toBe(45 * 60);
    await p.turn("lamp_timer", 0, { deviceId: "bf1" }, true);
    expect(lamp.sets.at(-1)).toEqual({ "26": 0 }); // Ending it leaves the switch alone.
    await p.turn("lamp_timer", 3, { deviceId: "bf2" });
    expect(plain.lamp.sets).toEqual([]);
  });

  test("a tile made for Tuya lamps before works on", async () => {
    const { lamp, port } = await lampOn("3.4");
    const p = await plugin({ bf1: port }, [KNOWN("bf1", "3.4")]);
    await p.press("tuya_toggle", { deviceId: "bf1" });
    expect(lamp.dps["20"]).toBe(true);
  });

  test("a lamp without power shows that, and comes back by itself", async () => {
    const { lamp, port } = await lampOn("3.4", { ...COLOUR_LAMP, "20": true });
    const p = await plugin({ bf1: port }, [KNOWN("bf1", "3.4")]);
    await p.appear("lamp_toggle", { deviceId: "bf1" });
    await until(() => p.lamps()[0]?.state === "online");
    await lamp.stop();
    await until(() => p.shown("lamp_toggle")?.valueText === "No answer");
    expect(p.lamps()[0]).toMatchObject({ state: "offline" });
    await lamp.start(port);
    await until(() => p.shown("lamp_toggle")?.valueText === "51%");
  });

  test("a command on a connection that died unnoticed goes over a new one", async () => {
    const { lamp, port } = await lampOn("3.5");
    const p = await plugin({ bf1: port }, [KNOWN("bf1", "3.5")]);
    await p.appear("lamp_toggle", { deviceId: "bf1" });
    await until(() => p.lamps()[0]?.state === "online");
    lamp.silent = true;
    const pressed = p.press("lamp_toggle", { deviceId: "bf1" });
    await new Promise((r) => setTimeout(r, 200));
    lamp.silent = false;
    await pressed;
    expect(lamp.sets).toEqual([{ "20": true }]);
    expect(lamp.connections).toBe(2);
  });

  test("follows a lamp to its new address", async () => {
    const { port } = await lampOn("3.3");
    const p = await plugin({ bf1: port }, [{ ...KNOWN("bf1", "3.3"), ip: "127.0.0.9" }]);
    p.announce({ id: "bf1", ip: "127.0.0.1", version: "3.3" });
    await until(() => p.lamps()[0]?.state === "online");
    expect(JSON.parse(String(p.settings._tuya))[0]).toMatchObject({ ip: "127.0.0.1", key: KEY });
  });
});

describe("lamp wizard", () => {
  test("finds a lamp, takes its key from Tuya, and never shows the key or the access data", async () => {
    const { port } = await lampOn("3.5");
    const p = await plugin({ bf1: port }, null, async () => [{ id: "bf1", name: "Desk", localKey: KEY }]);
    expect(p.lamps()).toEqual([]);
    const search = p.order({ do: "search", n: 1 });
    await until(() => p.calls() > 0);
    p.announce({ id: "bf1", ip: "127.0.0.1", version: "3.5" });
    await search;
    await until(() => p.settings.tuyaStatus === "Devices found on the network: 1");
    expect(p.lamps()).toMatchObject([{ value: "bf1", state: "no_key" }]);

    await p.order({ do: "fetch", accessId: "ACCESS", accessSecret: "SECRET", region: "eu", n: 2 });
    expect(p.settings.tuyaOrder).toBe("");
    await until(() => p.settings.tuyaStatus === "Ready. Lamps that answer: 1");
    expect(p.lamps()).toMatchObject([{ label: "Desk", state: "online" }]);
    const open = JSON.stringify({ ...p.settings, _tuya: "" }) + p.logs.join() + JSON.stringify(p.sent.filter((m) => m.event !== "saveSettings"));
    for (const secret of [KEY, "ACCESS", "SECRET"]) expect(open).not.toContain(secret);
    expect(JSON.stringify(p.sent)).not.toMatch(/ACCESS|SECRET/);

    await p.homeOrder({ do: "rename", id: "bf1", name: "Kitchen", n: 3 });
    await until(() => p.lamps()[0]?.label === "Kitchen");
    await p.homeOrder({ do: "remove", id: "bf1", n: 4 });
    await until(() => p.lamps().length === 0);
  });

  test("a key by hand: wrong length, wrong key, right key", async () => {
    const { port } = await lampOn("3.4");
    const p = await plugin({ bf1: port }, null);
    await p.order({ do: "add", id: "bf1", key: "short", n: 1 });
    await until(() => p.settings.tuyaStatus === "A local key has exactly 16 characters.");
    await p.order({ do: "add", id: "bf1", key: "fedcba9876543210", ip: "127.0.0.1", name: "Desk", n: 2 });
    await until(() => String(p.settings.tuyaStatus).startsWith("0 of 1"));
    await p.order({ do: "add", id: "bf1", key: KEY, n: 3 });
    await until(() => p.settings.tuyaStatus === "Ready. Lamps that answer: 1");
    expect(p.lamps()).toMatchObject([{ label: "Desk", state: "online" }]);
    expect(JSON.parse(String(p.settings._tuya))).toMatchObject([{ version: "3.4" }]);
  });

  test("says why Tuya gave no keys", async () => {
    const p = await plugin({}, null, async () => { throw new TuyaCloudError("wrong_access", 1004); });
    await p.order({ do: "fetch", accessId: "a", accessSecret: "b", region: "eu", n: 1 });
    await until(() => String(p.settings.tuyaStatus).startsWith("Tuya refused the Access ID"));
  });

  test("takes over the devices once typed in as JSON", async () => {
    const p = await plugin({}, null);
    p.settings.tuyaDevicesJson = JSON.stringify([{ id: "bf9", ip: "192.168.1.4", localKey: KEY }]);
    await p.runtime.stopAll();
    const again = new PluginRuntime((m) => { if (m.event === "saveSettings") Object.assign(p.settings, m.settings); });
    again.register(createSmartHomePlugin({ tuya: { open: () => Promise.reject(new Error("away")), discover: () => ({ call() {}, close() {} }), fetchKeys: async () => [], searchMs: 1, retryMs: 1000 } }));
    await again.handleMessage({ event: "registered", devices: [], settings: { "smart-home": { ...p.settings } } });
    cleanUp.push(() => again.stopAll());
    expect(p.settings.tuyaDevicesJson).toBe("");
    expect(p.lamps()).toMatchObject([{ value: "bf9", state: "offline" }]);
    expect(JSON.parse(String(p.settings._tuya))).toMatchObject([{ id: "bf9", ip: "192.168.1.4" }]);
  });
});

describe("announcements, which anyone on the network can send", () => {
  const announcements = (p: Awaited<ReturnType<typeof plugin>>, n: number, make: (i: number) => Announcement) => {
    for (let i = 0; i < n; i++) p.announce(make(i));
  };
  const writes = (p: Awaited<ReturnType<typeof plugin>>, key: string) => p.sent.filter((m) => m.event === "saveSettings" && key in m.settings).length;

  test("unknown devices are taken only during a search, up to a limit, and are not stored", async () => {
    const p = await plugin({}, []);
    const search = p.order({ do: "search", n: 1 });
    await until(() => p.calls() > 0);
    announcements(p, 500, (i) => ({ id: `x${i}`, ip: "10.0.0.9", version: "3.3" }));
    p.announce({ id: "y".repeat(65), ip: "10.0.0.9", version: "3.3" });
    await search;
    await until(() => String(p.settings.tuyaStatus).startsWith("Devices found"));
    expect(p.lamps()).toHaveLength(64);
    expect(writes(p, "_tuya")).toBeLessThanOrEqual(1);
    const before = p.sent.length;
    await p.homeOrder({ do: "remove", id: "x1", n: 2 });
    await until(() => p.lamps().length === 63);
    announcements(p, 5, (i) => ({ id: `z${i}`, ip: "10.0.0.9", version: "3.3" }));
    expect(p.lamps()).toHaveLength(63);
    expect(p.sent.length).toBeGreaterThan(before);
  });

  test("false addresses for a lamp write nothing, and do not cut off one that answers", async () => {
    const { port } = await lampOn("3.3");
    const p = await plugin({ bf1: port }, [KNOWN("bf1", "3.3"), { ...KNOWN("bf2", "3.3"), ip: "" }]);
    await until(() => p.lamps().find((l) => l.value === "bf1")?.state === "online");
    const before = [writes(p, "_tuya"), writes(p, "lights")];
    announcements(p, 50, (i) => ({ id: i % 2 ? "bf1" : "bf2", ip: `127.0.0.${i + 2}`, version: "3.3" }));
    await new Promise((r) => setTimeout(r, 100));
    expect([writes(p, "_tuya"), writes(p, "lights")]).toEqual(before);
    expect(p.lamps().find((l) => l.value === "bf1")).toMatchObject({ state: "online" });
  });
});
