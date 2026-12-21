import { afterEach, describe, expect, test, vi } from "vitest";
import { Bridge, type Transport, nativeTransport } from "./client";
import { MockApp } from "./mock";
import { BridgeError } from "./types";

function fakeTransport() {
  const sent: Array<{ id: number; method: string; params: unknown }> = [];
  let handler: (m: unknown) => void = () => {};
  const t: Transport = { kind: "mock", send: (text) => sent.push(JSON.parse(text)), listen: (h) => (handler = h) };
  return { t, sent, deliver: (m: unknown) => handler(m) };
}

afterEach(() => vi.useRealTimers());

describe("bridge client", () => {
  test("answers in any order, as text or object", async () => {
    const { t, sent, deliver } = fakeTransport();
    const b = new Bridge(t);
    const a = b.request("devices.list", {});
    const c = b.request("layout.get", { deviceId: "x" });
    deliver({ id: sent[1]!.id, result: { layout: null, sync: { state: "none", progress: null, error: null } } });
    deliver(JSON.stringify({ id: sent[0]!.id, result: { devices: [], selected: null } }));
    await expect(c).resolves.toMatchObject({ layout: null });
    await expect(a).resolves.toEqual({ devices: [], selected: null });
  });

  test("errors carry the code; unknown codes become bad_request", async () => {
    const { t, sent, deliver } = fakeTransport();
    const b = new Bridge(t);
    const a = b.request("layout.send", { deviceId: "x" });
    const c = b.request("layout.send", { deviceId: "y" });
    deliver({ id: sent[0]!.id, error: { code: "busy", detail: "conflict" } });
    deliver({ id: sent[1]!.id, error: { code: "not_connected" } });
    await expect(a).rejects.toMatchObject({ code: "busy" });
    await expect(c).rejects.toMatchObject({ code: "bad_request" });
  });

  test("events before app.info was answered are dropped", async () => {
    const { t, sent, deliver } = fakeTransport();
    const b = new Bridge(t);
    const seen: string[] = [];
    b.on("devices.changed", () => seen.push("devices"));
    deliver({ event: "devices.changed", params: { devices: [] } });
    const info = b.request("app.info", {});
    deliver({ id: sent[0]!.id, result: { platform: "macos", appVersion: "1", language: "en" } });
    await info;
    deliver({ event: "devices.changed", params: { devices: [] } });
    deliver("not json");
    expect(seen).toEqual(["devices"]);
  });

  test("no answer in time", async () => {
    vi.useFakeTimers();
    const { t } = fakeTransport();
    const p = new Bridge(t, 1000).request("devices.list", {});
    vi.advanceTimersByTime(1001);
    await expect(p).rejects.toBeInstanceOf(BridgeError);
  });

  test("macOS transport: answers arrive through window.deckpultReceive", () => {
    const posted: string[] = [];
    const win = { webkit: { messageHandlers: { deckpult: { postMessage: (s: string) => posted.push(s) } } } } as unknown as Window & { deckpultReceive?: (s: string) => void };
    const t = nativeTransport(win)!;
    expect(t.kind).toBe("macos");
    const got: unknown[] = [];
    t.listen((m) => got.push(m));
    win.deckpultReceive!("{\"id\":1}");
    t.send("x");
    expect(got).toEqual(["{\"id\":1}"]);
    expect(posted).toEqual(["x"]);
    expect(nativeTransport({} as Window)).toBeNull();
  });
});

describe("mock app", () => {
  async function start() {
    const app = new MockApp({ platform: "windows", language: "de" });
    app.latency = 0;
    app.sendStepMs = 0;
    const b = new Bridge(app);
    await b.request("app.info", {});
    return { app, b };
  }

  test("one deck per Tier 1 board, in different states", async () => {
    const { b } = await start();
    const { devices } = await b.request("devices.list", {});
    expect(devices.map((d) => [d.boardId, d.sync.state, d.connected])).toEqual([
      ["waveshare-esp32-s3-touch-lcd-7b", "synced", true],
      ["lcdwiki-es3c35p", "conflict", true],
      ["esp32-2424s012", "draft", false],
    ]);
  });

  test("save owns revision and refuses unknown top-level fields", async () => {
    const { b } = await start();
    const { layout } = await b.request("layout.get", { deviceId: "dp-7b-5c2e91" });
    const saved = await b.request("layout.save", { deviceId: "dp-7b-5c2e91", layout: { ...layout!, revision: 999 } });
    expect(saved.layout.revision).toBe(layout!.revision);
    await expect(b.request("layout.save", { deviceId: "dp-7b-5c2e91", layout: { ...layout!, extra: 1 } })).rejects.toMatchObject({ code: "invalid_layout" });
  });

  test("send reports progress and ends synced; busy during a conflict", async () => {
    const { b } = await start();
    const states: string[] = [];
    b.on("sync.changed", ({ sync }) => states.push(sync.state));
    await b.request("layout.send", { deviceId: "dp-7b-5c2e91" });
    await vi.waitFor(() => expect(states.at(-1)).toBe("synced"));
    expect(states[0]).toBe("sending");
    await expect(b.request("layout.send", { deviceId: "dp-35-a04f17" })).rejects.toMatchObject({ code: "busy" });
  });

  test("rename back to the default name", async () => {
    const { b } = await start();
    await b.request("device.rename", { deviceId: "dp-c3-77b0d2", name: "  " });
    const { devices } = await b.request("devices.list", {});
    expect(devices[2]!.name).toBe("DeckPult B0D2");
  });
});
