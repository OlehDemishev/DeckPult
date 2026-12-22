// End-to-end session behaviour: VirtualDeck (global WebSocket client) <-> MockHost over a real local WebSocket,
// encrypted with a test link key unless a test says otherwise.
import { create, fromBinary, fromJsonString, toBinary } from "@bufbuild/protobuf";
import type { AddressInfo } from "node:net";
import { WebSocketServer } from "ws";
import { readFileSync, writeFileSync, mkdtempSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, describe, expect, it } from "vitest";
import {
  type Envelope,
  EnvelopeSchema,
  ErrorCode,
  HelloAckSchema,
  LayoutBeginSchema,
  LayoutCommitSchema,
  LayoutPageSchema,
  type Page,
  PageSchema,
  PingSchema,
  PressType,
  QuestionAction,
  QuestionSchema,
  ScreenShape,
  ScreenPowerSchema,
  SettingsUpdateSchema,
  TileUpdateSchema,
  ActivePageSchema,
  Transport,
} from "../src/gen/deckpult_pb.js";
import { type Layout, VirtualDeck } from "../src/deck.js";
import { runScript, waitFor } from "../src/script.js";
import { helloFromBoard } from "../src/board.js";
import { deckMain, loadBoard } from "../src/node/cli.js";
import { MockHost } from "../src/node/mock-host.js";

// The two pages of the golden layout fixtures: main (HID, widget, folder) and claude (host, toggles, encoder).
const fixture = (name: string) =>
  fromJsonString(EnvelopeSchema, readFileSync(new URL(`../../../tests/protocol-fixtures/json/${name}.json`, import.meta.url), "utf8"));
const pageOf = (name: string): Page => {
  const body = fixture(name).body;
  if (body.case !== "layoutPage" || !body.value.page) throw new Error(`${name} is not a LayoutPage`);
  return body.value.page;
};
const LAYOUT: Layout = {
  layoutId: "desk",
  revision: 42,
  startPageId: "main",
  rotation: 0,
  pages: [pageOf("layout_page_first"), pageOf("layout_page_toggles")],
};

const DECK_ID = "dp-a1b2c3d4e5f6";
const KEY = new Uint8Array(32).map((_, i) => i);
const keys = () => new Map([[DECK_ID, KEY]]);
const newDeck = (board = "esp32-2424s012", slot = 0) => new VirtualDeck({ board: loadBoard(board), slot, deviceId: DECK_ID, linkKey: KEY });

let host: MockHost;
let deck: VirtualDeck;

async function setup(layout: Layout | undefined = LAYOUT): Promise<void> {
  host = await MockHost.start({ layout, hostName: "test-host", keys: keys() });
  deck = newDeck("esp32-2424s012", 2);
  await deck.connect(host.url);
  if (layout) await waitFor(deck, { layout: layout.layoutId, revision: layout.revision });
}

afterEach(async () => {
  await deck?.close();
  await host?.close();
});

const begin = (revision: number, pageCount: number, startPageId = "main") =>
  ({ case: "layoutBegin", value: create(LayoutBeginSchema, { layoutId: "next", revision, pageCount, startPageId }) }) as const;
const page = (revision: number, index: number, p: Page = LAYOUT.pages[index]!) =>
  ({ case: "layoutPage", value: create(LayoutPageSchema, { revision, index, page: p }) }) as const;
const commit = (revision: number) => ({ case: "layoutCommit", value: create(LayoutCommitSchema, { revision }) }) as const;

/**
 * Resolves when the host has received everything the deck sent so far. The deck changes its own state first and its
 * messages arrive later, so after `waitFor(deck, …)` they may still be on the way.
 */
async function received(): Promise<void> {
  const ping = host.send({ case: "ping", value: create(PingSchema, {}) });
  while ((await host.take("pong")).ack < ping); // skip the Pongs of the layout upload
}

/** Sends a body and expects the deck to answer with Error{in_reply_to = its seq}. */
async function expectError(body: Parameters<MockHost["send"]>[0], code: ErrorCode): Promise<void> {
  const seq = host.send(body);
  const { body: error } = await host.take("error");
  expect(error.value.inReplyTo).toBe(seq);
  expect(error.value.code).toBe(code);
}

describe("handshake", () => {
  it("sends Hello from the board profile first, then gets HelloAck", async () => {
    await setup(undefined);
    const hello = await host.take("hello");
    expect(hello.seq).toBe(1);
    expect(hello.ack).toBe(0);
    expect(hello.body.value).toMatchObject({
      protocolVersion: 1,
      deviceId: DECK_ID,
      boardId: "esp32-2424s012",
      width: 240,
      height: 240,
      shape: ScreenShape.ROUND,
      capabilities: { usbHid: false, ble: true, wifi: true, touchPoints: 1, psram: false },
      transport: Transport.WIFI,
      hostSlot: 2,
    });
    expect(deck.helloAck?.hostName).toBe("test-host");
  });

  it("fills capabilities of an S3 board with PSRAM and multitouch", () => {
    const hello = helloFromBoard(loadBoard("waveshare-esp32-s3-touch-lcd-7b"));
    expect(hello).toMatchObject({ width: 1024, height: 600, shape: ScreenShape.RECT, hostSlot: 0 });
    expect(hello.capabilities).toMatchObject({ usbHid: true, ble: true, wifi: true, touchPoints: 5, psram: true });
    expect(() => helloFromBoard(loadBoard("lcdwiki-es3c35p"), { slot: 3 })).toThrow(/slot/);
  });

  it("answers Ping with Pong and keeps seq/ack", async () => {
    host = await MockHost.start({ keys: keys() }); // no layout, whose confirming Pings would count too
    deck = newDeck();
    await deck.connect(host.url);
    await host.take("wifiStatus"); // sent after the HelloAck
    const pingSeq = host.send({ case: "ping", value: create(PingSchema, { timestampMs: 1797480000123n }) });
    const pong = await host.take("pong");
    expect(pong.body.value.timestampMs).toBe(1797480000123n);
    expect(pong.seq).toBe(4); // Hello was 1, WifiStatus after the HelloAck 2
    expect(pong.ack).toBe(pingSeq);
    expect(deck.hostAck).toBe(2); // host has seen our Hello and WifiStatus
  });

  it("rejects host messages before HelloAck", async () => {
    // A raw server that talks before acknowledging the Hello.
    const server = new WebSocketServer({ host: "127.0.0.1", port: 0 });
    await new Promise((r) => server.once("listening", r));
    const replies: Envelope[] = [];
    server.on("connection", (socket) => {
      socket.on("message", (data) => {
        const env = fromBinary(EnvelopeSchema, new Uint8Array(data as Buffer));
        replies.push(env);
        if (env.body.case !== "hello") return;
        const send = (seq: number, body: Envelope["body"]) => socket.send(toBinary(EnvelopeSchema, create(EnvelopeSchema, { seq, body })));
        send(1, { case: "activePage", value: create(ActivePageSchema, { pageId: "main" }) });
        send(2, { case: "helloAck", value: create(HelloAckSchema, { protocolVersion: 1 }) });
      });
    });
    deck = new VirtualDeck({ board: loadBoard("esp32-2424s012"), insecure: true });
    await deck.connect(`ws://127.0.0.1:${(server.address() as AddressInfo).port}/deck`);
    await expect.poll(() => replies.map((e) => [e.body.case, e.body.case === "error" ? e.body.value.inReplyTo : 0])).toEqual([
      ["hello", 0],
      ["error", 1],
      ["wifiStatus", 0],
      ["layoutState", 0],
    ]);
    await deck.close();
    server.close();
  });
});

describe("layout upload", () => {
  it("activates a complete upload on commit", async () => {
    await setup();
    expect(deck.layout?.pages.map((p) => p.pageId)).toEqual(["main", "claude"]);
    expect(deck.currentPageId).toBe("main");
    await received();
    expect(host.pending().filter((kind) => kind !== "pong")).toEqual(["hello", "wifiStatus", "layoutState", "layoutState"]); // no errors
  });

  it("sends the next page only after the deck has handled the last one", async () => {
    const order: string[] = [];
    let lastPage = 0;
    host = await MockHost.start({
      keys: keys(),
      onEnvelope: (direction, { seq, ack, body }) => {
        if (direction === "out" && body.case?.startsWith("layout")) {
          if (body.case !== "layoutBegin" && lastPage) order.push("sent early");
          if (body.case === "layoutPage") lastPage = seq;
          order.push(body.case);
        } else if (direction === "in" && lastPage && ack >= lastPage) lastPage = 0;
      },
    });
    deck = newDeck();
    await deck.connect(host.url);
    await host.sendLayout(LAYOUT);
    expect(deck.layout?.revision).toBe(42); // resolves only after the commit
    expect(order).toEqual(["layoutBegin", "layoutPage", "layoutPage", "layoutCommit"]);
  });

  it("keeps the current layout when a page is missing", async () => {
    await setup();
    host.send(begin(43, 2));
    host.send(page(43, 0));
    await expectError(commit(43), ErrorCode.BAD_LAYOUT);
    expect(deck.layout?.revision).toBe(42);
  });

  it("rejects a page with the wrong revision", async () => {
    await setup();
    host.send(begin(43, 2));
    host.send(page(43, 0));
    await expectError(page(41, 1), ErrorCode.BAD_LAYOUT);
    await expectError(commit(43), ErrorCode.BAD_LAYOUT); // page 1 never arrived
    expect(deck.layout?.revision).toBe(42);
  });

  it("rejects a commit with the wrong revision", async () => {
    await setup();
    host.send(begin(43, 1));
    host.send(page(43, 0));
    await expectError(commit(44), ErrorCode.BAD_LAYOUT);
    expect(deck.layout?.revision).toBe(42);
  });

  it("rejects a page index out of range", async () => {
    await setup();
    host.send(begin(43, 1));
    await expectError(page(43, 1), ErrorCode.BAD_LAYOUT);
  });

  it("discards staged pages on a new LayoutBegin", async () => {
    await setup();
    host.send(begin(43, 2));
    host.send(page(43, 0));
    host.send(page(43, 1));
    host.send(begin(44, 2, "claude")); // restart midway
    host.send(page(44, 1));
    await expectError(commit(44), ErrorCode.BAD_LAYOUT); // page 0 of 44 missing; 43's pages are gone
    expect(deck.layout?.revision).toBe(42);

    host.send(begin(45, 2, "claude"));
    host.send(page(45, 1));
    host.send(page(45, 0));
    host.send(commit(45));
    await waitFor(deck, { layout: "next", revision: 45, page: "claude" });
  });

  it("rejects a commit or page without begin", async () => {
    await setup();
    await expectError(commit(42), ErrorCode.BAD_LAYOUT);
    await expectError(page(42, 0), ErrorCode.BAD_LAYOUT);
  });

  it("rejects an unknown start page", async () => {
    await setup();
    host.send(begin(43, 1, "nowhere"));
    host.send(page(43, 0));
    await expectError(commit(43), ErrorCode.BAD_LAYOUT);
  });

  it("discards staged pages when the link is lost", async () => {
    host = await MockHost.start({ keys: keys() }); // no automatic layout on reconnect
    deck = newDeck();
    await deck.connect(host.url);
    await host.sendLayout(LAYOUT);
    host.send(begin(43, 1));
    host.send(page(43, 0));
    await received(); // the deck answers in order, so the page is staged now
    host.disconnect();
    await expect.poll(() => deck.connected).toBe(false);
    await deck.connect(host.url);
    host.send(commit(43));
    const { body } = await host.take("error");
    expect(body.value.code).toBe(ErrorCode.BAD_LAYOUT);
    expect(deck.layout?.revision).toBe(42);
  });
});

describe("presses", () => {
  it("goes back from a folder, and stays put when there is nowhere to go back to", async () => {
    await setup();
    deck.press("k4"); // main -> claude
    deck.press("back");
    expect(deck.currentPageId).toBe("main");
    host.send({ case: "activePage", value: create(ActivePageSchema, { pageId: "claude" }) });
    await waitFor(deck, { page: "claude" });
    deck.press("back");
    expect(deck.currentPageId).toBe("claude");
  });

  it("sends KeyEvent down/up for a host tile, down/long/up for a long press", async () => {
    await setup();
    deck.press("k4"); // folder -> claude, local
    expect(deck.currentPageId).toBe("claude");
    deck.press("stop");
    deck.press("stop", { long: true });
    const presses = [];
    for (let i = 0; i < 5; i++) presses.push((await host.take("keyEvent")).body.value);
    expect(presses.map((p) => [p.pageId, p.keyId, p.press])).toEqual([
      ["claude", "stop", PressType.DOWN],
      ["claude", "stop", PressType.UP],
      ["claude", "stop", PressType.DOWN],
      ["claude", "stop", PressType.LONG],
      ["claude", "stop", PressType.UP],
    ]);
  });

  it("runs HID tiles on the device without a KeyEvent", async () => {
    await setup();
    deck.press("k2");
    expect(deck.hidLog).toHaveLength(1);
    expect(deck.hidLog[0]).toMatchObject({ pageId: "main", keyId: "k2", delaysMs: [50, 0, 1000] });
    expect(deck.hidLog[0]!.actions.map((a) => a.kind.case)).toEqual(["text", "media", "hotkey"]);
    deck.press("k3"); // widget: host-side
    expect((await host.take("keyEvent")).body.value.keyId).toBe("k3"); // the first KeyEvent is the widget's
  });

  it("flips a HID toggle locally and records on/off actions", async () => {
    await setup();
    deck.press("k4");
    deck.press("mute");
    expect(deck.tile("claude", "mute")).toMatchObject({ on: true, label: "Muted", bgColor: 0xff0000 });
    deck.press("mute");
    expect(deck.tile("claude", "mute")).toMatchObject({ on: false, label: "Mute" });
    expect(deck.hidLog.map((r) => r.actions.length)).toEqual([1, 2]); // on: Tile.hid_actions, off: ToggleOn.hid_actions
    expect(deck.hidLog[1]!.delaysMs).toEqual([20]);
    deck.press("stop");
    expect((await host.take("keyEvent")).body.value.keyId).toBe("stop"); // no KeyEvent from the toggle
  });

  it("sends KeyEvent for a host toggle and flips only on TileUpdate", async () => {
    await setup();
    deck.press("k4");
    deck.press("mic");
    expect((await host.take("keyEvent")).body.value.keyId).toBe("mic");
    expect(deck.tile("claude", "mic")?.on).toBe(false);
    host.send({ case: "tileUpdate", value: create(TileUpdateSchema, { pageId: "claude", keyId: "mic", toggleState: true }) });
    await waitFor(deck, { tile: { key: "mic", on: true, label: "Mic on", iconId: "ic-mic", bgColor: 0x00ff00 } });
  });

  it("throws for a tile that is not on the current page", async () => {
    await setup();
    expect(() => deck.press("stop")).toThrow(/no tile "stop"/);
  });
});

describe("host updates", () => {
  it("applies TileUpdate: absent = unchanged, present-but-empty = cleared", async () => {
    await setup();
    const update = (fields: object) =>
      host.send({ case: "tileUpdate", value: create(TileUpdateSchema, { pageId: "main", keyId: "k1", ...fields }) });
    update({ valueText: "73%", progress: 0.73 });
    await waitFor(deck, { tile: { key: "k1", label: "Spotlight", iconId: "ic-search", valueText: "73%", progress: 0.73 } });
    update({ label: "CPU" });
    await waitFor(deck, { tile: { key: "k1", label: "CPU", valueText: "73%", progress: 0.73 } });
    update({ label: "", valueText: "", progress: -1, bgColor: 0, iconId: "" });
    await waitFor(deck, { tile: { key: "k1", label: "", valueText: "", progress: -1, bgColor: 0, iconId: "" } });
  });

  it("keeps the weather report", async () => {
    await setup();
    const send = (fields: object) =>
      host.send({ case: "tileUpdate", value: create(TileUpdateSchema, { pageId: "@weather", ...fields }) });
    send({ keyId: "now", label: "Berlin", valueText: "5°", iconId: "rain" });
    send({ keyId: "now", valueText: "6°" });
    await expect.poll(() => deck.weather.get("now")).toEqual({ label: "Berlin", value: "6°", icon: "rain" });
  });

  it("keeps the state of the side strips", async () => {
    await setup();
    const update = (fields: object) =>
      host.send({ case: "tileUpdate", value: create(TileUpdateSchema, { pageId: "@side", ...fields }) });
    update({ keyId: "volume", progress: 0.5, toggleState: true });
    update({ keyId: "media", valueText: "playing", toggleState: true });
    await expect.poll(() => deck.side).toEqual({ volume: 0.5, muted: true, media: "playing", mediaHost: true });
  });

  it("answers an unknown page or tile with Error", async () => {
    await setup();
    await expectError({ case: "tileUpdate", value: create(TileUpdateSchema, { pageId: "nope", keyId: "k1" }) }, ErrorCode.UNKNOWN_PAGE);
    await expectError({ case: "tileUpdate", value: create(TileUpdateSchema, { pageId: "main", keyId: "nope" }) }, ErrorCode.UNKNOWN_TILE);
    await expectError({ case: "tileUpdate", value: create(TileUpdateSchema, { pageId: "@side", keyId: "nope" }) }, ErrorCode.UNKNOWN_TILE);
    await expectError({ case: "activePage", value: create(ActivePageSchema, { pageId: "nope" }) }, ErrorCode.UNKNOWN_PAGE);
  });

  it("switches page on ActivePage", async () => {
    await setup();
    host.send({ case: "activePage", value: create(ActivePageSchema, { pageId: "claude" }) });
    await waitFor(deck, { page: "claude" });
  });

  it("turns the screen off and on at ScreenPower", async () => {
    await setup();
    host.send({ case: "screenPower", value: create(ScreenPowerSchema, { on: false }) });
    await expect.poll(() => deck.screenOn).toBe(false);
    host.send({ case: "screenPower", value: create(ScreenPowerSchema, { on: true }) });
    await expect.poll(() => deck.screenOn).toBe(true);
  });

  it("shows a question and sends one answer", async () => {
    await setup();
    host.send({ case: "question", value: create(QuestionSchema, { id: "q1", text: "Merge it?", answers: ["Merge", "Not yet"] }) });
    await expect.poll(() => deck.question?.text).toBe("Merge it?");
    expect(() => deck.answerQuestion(QuestionAction.OPEN)).toThrow("no key OPEN");
    deck.answerQuestion(QuestionAction.SECOND);
    expect(() => deck.answerQuestion(QuestionAction.FIRST)).toThrow("no key FIRST");
    deck.answerQuestion(QuestionAction.CLOSE);
    host.send({ case: "question", value: create(QuestionSchema) });
    await expect.poll(() => deck.question).toBeUndefined();
  });

  it("applies SettingsUpdate field by field", async () => {
    await setup();
    host.send({ case: "settingsUpdate", value: create(SettingsUpdateSchema, { brightness: 0, screensaver: "clock", language: "uk" }) });
    await waitFor(deck, { settings: { brightness: 0, screensaver: "clock", language: "uk" } });
    host.send({ case: "settingsUpdate", value: create(SettingsUpdateSchema, { brightness: 80 }) });
    await waitFor(deck, { settings: { brightness: 80, screensaver: "clock", language: "uk" } });
    expect(deck.settings.sleepAfterS).toBeUndefined();
  });
});

describe("scripts and CLI", () => {
  it("runs a script and reports the failing step", async () => {
    await setup();
    const ok = await runScript(deck, [{ expect: { page: "main" } }, { press: "k4" }, { expect: { page: "claude" } }]);
    expect(ok).toEqual({ ok: true });
    const bad = await runScript(deck, [{ wait: 1 }, { expect: { page: "main" }, timeoutMs: 50 }]);
    expect(bad).toMatchObject({ ok: false, failedStep: 2, message: 'page: expected "main", got "claude"' });
  });

  it("exits 0 when the script passes and 1 when it fails", async () => {
    host = await MockHost.start({ layout: LAYOUT, insecure: true });
    const dir = mkdtempSync(join(tmpdir(), "vdeck-"));
    const script = (steps: unknown) => {
      const file = join(dir, `s${Math.random()}.json`);
      writeFileSync(file, JSON.stringify(steps));
      return file;
    };
    const quiet = () => {};
    const args = ["--url", host.url, "--insecure", "--board", "lcdwiki-es3c35p", "--script"];
    const pass = script([{ expect: { layout: "desk" } }, { press: "k4" }, { press: "stop" }, { expect: { page: "claude" } }]);
    expect(await deckMain([...args, pass], quiet)).toBe(0);
    expect((await host.take("keyEvent")).body.value.keyId).toBe("stop");
    const fail = script([{ expect: { page: "claude" }, timeoutMs: 100 }]);
    expect(await deckMain([...args, fail], quiet)).toBe(1);
    expect(await deckMain(["--url", "ws://127.0.0.1:1/deck", "--insecure", "--board", "lcdwiki-es3c35p", "--script", pass], quiet)).toBe(1);
  });
});
