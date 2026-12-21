// Link and session rules of docs/LINK.md end to end: the encrypted Wi-Fi link and its refusals, USB opening and
// framing (in memory and through a real pseudo terminal), timeouts, protocol mismatch, WifiConfig, several links.
import { create, fromBinary, fromJsonString, toBinary } from "@bufbuild/protobuf";
import { execFileSync } from "node:child_process";
import { mkdtempSync, readFileSync, writeFileSync } from "node:fs";
import type { AddressInfo } from "node:net";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { WebSocket as WsClient, WebSocketServer } from "ws";
import { afterEach, describe, expect, it } from "vitest";
import { helloFromBoard, virtualDeviceId } from "../src/board.js";
import { type Body, type Layout, VirtualDeck } from "../src/deck.js";
import {
  type Envelope,
  EnvelopeSchema,
  ErrorCode,
  HelloAckSchema,
  HelloSchema,
  KeyEventSchema,
  LayoutBeginSchema,
  LayoutCommitSchema,
  PingSchema,
  PressType,
  Transport,
  WifiConfigSchema,
  WifiState,
} from "../src/gen/deckpult_pb.js";
import { toHex } from "../src/link/bytes.js";
import { encodeUsbFrame, UsbFrameReader } from "../src/link/usb.js";
import { encodeDeckHandshake, isDeviceId, MAX_WIFI_PACKET, parseHostHandshake, randomNonce, WifiCipher } from "../src/link/wifi.js";
import { envelopeForLog } from "../src/redact.js";
import { waitFor, sleep } from "../src/script.js";
import { deckMain, loadBoard, mockHostMain } from "../src/node/cli.js";
import { MockHost } from "../src/node/mock-host.js";
import { createPty } from "../src/node/serial.js";

const DECK_ID = "dp-a1b2c3d4e5f6";
const KEY = new Uint8Array(32).map((_, i) => i);
const keys = () => new Map([[DECK_ID, KEY]]);
const fixture = (name: string) =>
  fromJsonString(EnvelopeSchema, readFileSync(new URL(`../../../tests/protocol-fixtures/json/${name}.json`, import.meta.url), "utf8"));
const pageOf = (name: string) => {
  const body = fixture(name).body;
  if (body.case !== "layoutPage" || !body.value.page) throw new Error(`${name} is not a LayoutPage`);
  return body.value.page;
};
const LAYOUT: Layout = { layoutId: "desk", revision: 42, startPageId: "main", rotation: 0, pages: [pageOf("layout_page_first"), pageOf("layout_page_toggles")] };
const env = (seq: number, body: Body, ack = 0) => toBinary(EnvelopeSchema, create(EnvelopeSchema, { seq, ack, body }));
const ping = (_seq?: number): Body => ({ case: "ping", value: create(PingSchema, { timestampMs: 7n }) });

const cleanup: (() => unknown)[] = [];
afterEach(async () => {
  for (const f of cleanup.splice(0).reverse()) await f();
});

async function startHost(options: Parameters<typeof MockHost.start>[0] = {}): Promise<MockHost> {
  const host = await MockHost.start({ keys: keys(), ...options });
  cleanup.push(() => host.close());
  return host;
}

function newDeck(options: Partial<ConstructorParameters<typeof VirtualDeck>[0]> = {}): VirtualDeck {
  const deck = new VirtualDeck({ board: loadBoard("esp32-2424s012"), deviceId: DECK_ID, linkKey: KEY, ...options });
  cleanup.push(() => deck.close());
  return deck;
}

/** A raw WebSocket client (the `ws` package, so it can send an Origin header). Resolves once open, or with the HTTP status. */
function rawClient(url: string, headers: Record<string, string> = {}): Promise<WsClient | number> {
  return new Promise((resolve) => {
    const ws = new WsClient(url, { headers });
    ws.binaryType = "nodebuffer";
    ws.once("open", () => resolve(ws));
    ws.once("unexpected-response", (_req, res) => resolve(res.statusCode ?? 0));
    ws.once("error", () => resolve(0));
    cleanup.push(() => ws.terminate());
  });
}
const closed = (ws: WsClient) => new Promise<void>((resolve) => (ws.readyState === ws.CLOSED ? resolve() : ws.once("close", () => resolve())));
const nextMessage = (ws: WsClient) => new Promise<Uint8Array>((resolve) => ws.once("message", (d: Buffer) => resolve(new Uint8Array(d))));

/** Raw deck over Wi-Fi: does the handshake with `key` and returns a way to send sealed envelopes. */
async function rawDeck(host: MockHost, deviceId = DECK_ID, key = KEY) {
  const ws = (await rawClient(host.url)) as WsClient;
  const nonceDeck = randomNonce();
  const reply = nextMessage(ws);
  ws.send(encodeDeckHandshake(deviceId, nonceDeck));
  const nonceHost = parseHostHandshake(await reply);
  const cipher = await WifiCipher.create("deck", key, deviceId, nonceDeck, nonceHost);
  const hello = (id = deviceId) => env(1, { case: "hello", value: helloFromBoard(loadBoard("esp32-2424s012"), { deviceId: id }) });
  return { ws, cipher, hello, send: async (bytes: Uint8Array) => ws.send(await cipher.seal(bytes)) };
}

/** The deck behind an in-memory USB cable to the mock host (delivery is asynchronous and in order). */
function usbPair(deck: VirtualDeck, host: MockHost) {
  let hostSide: { push(b: Uint8Array): void } | undefined;
  const deckSide = deck.attachUsb((bytes) => setImmediate(() => hostSide?.push(bytes)));
  const h = host.attachUsb((bytes) => setImmediate(() => deckSide.push(bytes)));
  hostSide = h;
  return { deckSide, hostLink: h.link };
}

/** The host's end of a USB cable to the deck, by hand: frames in, frames and log text out. */
function usbProbe(deck: VirtualDeck) {
  const frames: Envelope[] = [];
  let text = "";
  const reader = new UsbFrameReader({
    envelope: (b) => frames.push(fromBinary(EnvelopeSchema, b)),
    text: (b) => (text += new TextDecoder().decode(b)),
  });
  const usb = deck.attachUsb((bytes) => reader.push(bytes));
  return { usb, frames, text: () => text, flush: () => reader.push(new Uint8Array([0])), send: (bytes: Uint8Array) => usb.push(encodeUsbFrame(bytes)) };
}

describe("Wi-Fi: refusals", () => {
  it("refuses a deck with the wrong key, and leaves no link behind", async () => {
    const host = await startHost();
    const wrong = KEY.slice();
    wrong[31]! ^= 1;
    const deck = newDeck({ linkKey: wrong });
    await expect(deck.connect(host.url)).rejects.toThrow();
    expect(host.links).toEqual([]);
    expect(deck.links).toEqual([]);
  });

  it("answers an unknown device id like a known one, then ends at its first packet", async () => {
    const host = await startHost();
    const raw = await rawDeck(host, "dp-000000000001", KEY); // gets a host handshake although the id is unknown
    await raw.send(raw.hello());
    await closed(raw.ws);
    expect(host.links).toEqual([]);
  });

  it("refuses an Origin header, another path, and more than 8 unauthenticated connections", async () => {
    const host = await startHost();
    expect(await rawClient(host.url, { Origin: "https://example.com" })).toBe(403);
    expect(await rawClient(host.url.replace("/deck", "/other"))).toBe(404);
    expect(await rawClient(`${host.url}?x=1`)).toBe(404);
    const open = await Promise.all(Array.from({ length: 8 }, () => rawClient(host.url)));
    expect(open.every((ws) => typeof ws !== "number")).toBe(true);
    expect(await rawClient(host.url)).toBe(503);
    (open[0] as WsClient).terminate();
    await sleep(50);
    expect(typeof (await rawClient(host.url))).not.toBe("number"); // a slot is free again
  });

  it("drops a connection that is not authenticated in time", async () => {
    const host = await startHost({ timing: { wifiAuthTimeoutMs: 100 } });
    const ws = (await rawClient(host.url)) as WsClient;
    const t = Date.now();
    await closed(ws);
    expect(Date.now() - t).toBeGreaterThanOrEqual(80);
  });

  it("ends the connection when the first packet is not Hello, or Hello names another deck", async () => {
    const host = await startHost();
    const a = await rawDeck(host);
    await a.send(env(1, ping(1)));
    await closed(a.ws);
    const b = await rawDeck(host);
    await b.send(b.hello("dp-a1b2c3d4e5f7"));
    await closed(b.ws);
    expect(host.links).toEqual([]);
  });

  it("ends the link on a replayed packet, a text message, a malformed handshake or an oversized packet", async () => {
    const host = await startHost();
    const a = await rawDeck(host);
    const first = await a.cipher.seal(a.hello());
    a.ws.send(first);
    await host.waitForLink(Transport.WIFI);
    a.ws.send(first); // replay
    await closed(a.ws);
    expect(host.links).toEqual([]);

    const b = await rawDeck(host);
    b.ws.send("hello", { binary: false });
    await closed(b.ws);

    const c = (await rawClient(host.url)) as WsClient;
    c.send(new Uint8Array([0x44, 0x50, 0x57, 0x31, 0]));
    await closed(c);

    const d = await rawDeck(host);
    await d.send(d.hello());
    await host.waitForLink(Transport.WIFI);
    d.ws.send(new Uint8Array(MAX_WIFI_PACKET + 1));
    await closed(d.ws);
  });

  it("deck: ends the link on a malformed host handshake or a packet that does not decrypt", async () => {
    for (const answer of [new Uint8Array([1, 2, 3]), "garbage-after-handshake"] as const) {
      const server = new WebSocketServer({ host: "127.0.0.1", port: 0 });
      cleanup.push(() => new Promise((r) => server.close(r)));
      await new Promise((r) => server.once("listening", r));
      server.on("connection", (socket) =>
        socket.once("message", () => {
          if (answer instanceof Uint8Array) return socket.send(answer);
          socket.send(new Uint8Array([0x44, 0x50, 0x57, 0x31, ...randomNonce()]));
          socket.send(new Uint8Array(40).fill(9));
        }),
      );
      const deck = newDeck();
      await expect(deck.connect(`ws://127.0.0.1:${(server.address() as AddressInfo).port}/deck`)).rejects.toThrow();
      expect(deck.links).toEqual([]);
    }
  });

  it("refuses the insecure mode off loopback and a missing key", async () => {
    await expect(newDeck({ linkKey: undefined, insecure: true }).connect("ws://192.0.2.1:8765/deck")).rejects.toThrow(/loopback/);
    await expect(newDeck({ linkKey: undefined }).connect("ws://127.0.0.1:1/deck")).rejects.toThrow(/link key/);
    await expect(newDeck({ insecure: true }).connect("ws://127.0.0.1:1/deck")).rejects.toThrow(/either/);
    await expect(MockHost.start({ insecure: true, listen: "0.0.0.0" })).rejects.toThrow(/loopback/);
  });
});

describe("Wi-Fi: sessions", () => {
  it("reconnects with a fresh session and fresh counters; a new link replaces the old one", async () => {
    const host = await startHost({ layout: LAYOUT });
    const deck = newDeck();
    await deck.connect(host.url);
    await waitFor(deck, { revision: 42 });
    host.disconnect();
    await sleep(50);
    expect(deck.links).toEqual([]);
    await deck.connect(host.url);
    const hellos = host.received.filter((e) => e.body.case === "hello");
    expect(hellos.map((e) => e.seq)).toEqual([1, 1]);

    const twin = newDeck();
    await twin.connect(host.url); // same device id: replaces the first deck's link
    await sleep(50);
    expect(deck.links).toEqual([]);
    expect(host.links.length).toBe(1);
  });

  it("host pings; the deck answers Pong", async () => {
    const host = await startHost({ timing: { pingIntervalMs: 30 } });
    const deck = newDeck();
    await deck.connect(host.url);
    const pong = await host.take("pong", 1000);
    expect(pong.body.value.timestampMs).toBeGreaterThan(0n);
  });

  it("the deck drops a silent host after the idle timeout and discards a half-sent layout", async () => {
    const host = await startHost({ timing: { pingIntervalMs: 60_000 } });
    const deck = newDeck({ timing: { idleTimeoutMs: 150 } });
    await deck.connect(host.url);
    host.send({ case: "layoutBegin", value: create(LayoutBeginSchema, { layoutId: "x", revision: 1, pageCount: 1 }) });
    await sleep(350);
    expect(deck.links).toEqual([]);
    await sleep(50);
    expect(host.links).toEqual([]);
  });

  it("the host drops a silent deck after the idle timeout", async () => {
    const host = await startHost({ timing: { idleTimeoutMs: 150, pingIntervalMs: 60_000 } });
    const deck = newDeck();
    await deck.connect(host.url);
    await sleep(350);
    expect(host.links).toEqual([]);
    expect(deck.links).toEqual([]);
  });

  it("protocol mismatch: the link stays up for Hello, HelloAck, Ping, Pong and Error only", async () => {
    const server = new WebSocketServer({ host: "127.0.0.1", port: 0 });
    cleanup.push(() => new Promise((r) => server.close(r)));
    await new Promise((r) => server.once("listening", r));
    const replies: Envelope[] = [];
    server.on("connection", (socket) => {
      socket.on("message", (data: Buffer) => {
        const e = fromBinary(EnvelopeSchema, new Uint8Array(data));
        replies.push(e);
        if (e.body.case !== "hello") return;
        socket.send(env(1, { case: "helloAck", value: create(HelloAckSchema, { protocolVersion: 2 }) }));
        socket.send(env(2, { case: "layoutBegin", value: create(LayoutBeginSchema, { layoutId: "x", revision: 1, pageCount: 1 }) }));
        socket.send(env(3, ping(3)));
      });
    });
    const deck = newDeck({ linkKey: undefined, insecure: true });
    const ack = await deck.connect(`ws://127.0.0.1:${(server.address() as AddressInfo).port}/deck`);
    expect(ack.protocolVersion).toBe(2);
    await sleep(50);
    expect(replies.map((e) => [e.body.case, e.body.case === "error" ? e.body.value.code : 0])).toEqual([
      ["hello", 0],
      ["error", ErrorCode.UNEXPECTED_MESSAGE],
      ["pong", 0],
    ]);
    expect(deck.links.length).toBe(1);
    expect(deck.connected).toBe(false); // not used for presses or layouts
  });

  it("refuses WifiConfig over Wi-Fi", async () => {
    const host = await startHost();
    const deck = newDeck();
    await deck.connect(host.url);
    const seq = host.send({ case: "wifiConfig", value: create(WifiConfigSchema, { ssid: "Lab", linkKey: KEY, hostAddress: "127.0.0.1", port: 1 }) });
    const { body } = await host.take("error");
    expect(body.value).toMatchObject({ code: ErrorCode.UNEXPECTED_MESSAGE, inReplyTo: seq });
    expect(deck.wifiConfig).toBeUndefined();
  });
});

describe("USB: opening and framing", () => {
  it("deck: silent until a host Envelope with seq 1, then Hello (not Pong); a new seq 1 restarts the session", async () => {
    const deck = newDeck();
    const probe = usbProbe(deck);
    deck.log("boot");
    probe.send(env(5, ping(5))); // no session yet: ignored
    probe.usb.push(new Uint8Array([1, 2, 3, 0, 0x41, 0x42, 0x0a, 0])); // garbage and text: ignored
    expect(probe.frames).toEqual([]);
    expect(probe.text()).toContain("deckpult: boot\n"); // visible at once: the deck ends log lines with a zero byte

    probe.send(env(1, ping(1)));
    expect(probe.frames.map((e) => [e.seq, e.ack, e.body.case])).toEqual([[1, 1, "hello"]]);
    const hello = probe.frames[0]!.body.value as { transport: Transport; deviceId: string };
    expect(hello.transport).toBe(Transport.USB);
    probe.send(env(2, { case: "helloAck", value: create(HelloAckSchema, { protocolVersion: 1 }) }, 1));
    probe.send(env(3, { case: "layoutBegin", value: create(LayoutBeginSchema, { layoutId: "x", revision: 1, pageCount: 1 }) }));
    probe.send(env(1, ping(1))); // the host restarts: staged pages are gone
    probe.send(env(2, { case: "helloAck", value: create(HelloAckSchema, { protocolVersion: 1 }) }, 2));
    probe.send(env(3, { case: "layoutCommit", value: create(LayoutCommitSchema, { revision: 1 }) }));
    const cases = probe.frames.map((e) => [e.seq, e.body.case]);
    expect(cases).toEqual([
      [1, "hello"],
      [2, "wifiStatus"],
      [3, "layoutState"],
      [1, "hello"],
      [2, "wifiStatus"],
      [3, "layoutState"],
      [4, "error"],
    ]);
    expect(probe.frames.at(-1)!.body.value).toMatchObject({ code: ErrorCode.BAD_LAYOUT, inReplyTo: 3 });
    probe.flush();
    expect(probe.text()).toMatch(/deckpult: link usb: session started\n.*deckpult: link usb: session started/s);
  });

  it("host: Ping with seq 1 once per interval until Hello; no Hello in time = leave the port alone", async () => {
    const host = await startHost({ timing: { usbOpenPingMs: 30, usbHelloTimeoutMs: 200 } });
    const frames: Envelope[] = [];
    const reader = new UsbFrameReader({ envelope: (b) => frames.push(fromBinary(EnvelopeSchema, b)) });
    let gaveUp = false;
    host.attachUsb((b) => reader.push(b), () => (gaveUp = true));
    await sleep(300);
    expect(gaveUp).toBe(true);
    expect(host.links).toEqual([]);
    expect(frames.length).toBeGreaterThanOrEqual(4);
    expect(frames.every((e) => e.seq === 1 && e.body.case === "ping")).toBe(true);
    const count = frames.length;
    await sleep(100);
    expect(frames.length).toBe(count);
  });

  it("host: rule 2 before Hello, a bad device id, and a protocol mismatch", async () => {
    const host = await startHost({ layout: LAYOUT });
    const frames: Envelope[] = [];
    const reader = new UsbFrameReader({ envelope: (b) => frames.push(fromBinary(EnvelopeSchema, b)) });
    const { push } = host.attachUsb((b) => reader.push(b));
    const key = { case: "keyEvent", value: create(KeyEventSchema, { pageId: "main", keyId: "k1", press: PressType.DOWN }) } as const;
    push(encodeUsbFrame(env(1, key)));
    push(encodeUsbFrame(env(1, { case: "hello", value: create(HelloSchema, { protocolVersion: 1, deviceId: "vd-esp32" }) })));
    push(encodeUsbFrame(env(1, { case: "hello", value: create(HelloSchema, { protocolVersion: 9, deviceId: DECK_ID }) })));
    push(encodeUsbFrame(env(2, key)));
    push(encodeUsbFrame(env(3, ping(3))));
    await sleep(20);
    const out = frames.filter((e) => e.body.case !== "ping");
    expect(out.map((e) => [e.body.case, e.body.case === "error" ? e.body.value.inReplyTo : 0])).toEqual([
      ["error", 1], // KeyEvent before Hello
      ["error", 1], // device id is not dp-<12 hex>
      ["helloAck", 0], // mismatch: answered, but no layout follows
      ["error", 2], // KeyEvent on a mismatched link
      ["pong", 0],
    ]);
    expect(host.bestLink).toBeUndefined();
  });

  it("garbage and log text around frames do not disturb a session", async () => {
    const host = await startHost({ layout: LAYOUT });
    const logs: string[] = [];
    const deck = newDeck({ onLog: (l) => logs.push(l) });
    let hostSide: { push(b: Uint8Array): void } | undefined;
    const noise = new Uint8Array(300).map((_, i) => (i * 131) % 256);
    const deckSide = deck.attachUsb((bytes) =>
      setImmediate(() => {
        hostSide?.push(noise);
        hostSide?.push(bytes);
      }),
    );
    hostSide = host.attachUsb((bytes) =>
      setImmediate(() => {
        deckSide.push(noise);
        deckSide.push(bytes);
      }),
    );
    await waitFor(deck, { revision: 42 });
    deck.press("k4");
    deck.press("stop");
    expect((await host.take("keyEvent")).body.value.keyId).toBe("stop");
  });
});

describe("WifiConfig and several links", () => {
  it("over USB: answers WifiStatus, rejects a short key, forgets on an empty ssid", async () => {
    const deck = newDeck();
    const probe = usbProbe(deck);
    probe.send(env(1, ping(1)));
    probe.send(env(2, { case: "helloAck", value: create(HelloAckSchema, { protocolVersion: 1 }) }, 1));
    const config = (ssid: string, linkKey = KEY) => ({ case: "wifiConfig", value: create(WifiConfigSchema, { ssid, password: "secret", linkKey, port: 1 }) }) as const;
    probe.send(env(3, config("Lab")));
    probe.send(env(4, config("Lab", KEY.subarray(0, 16))));
    probe.send(env(5, config("")));
    const out = probe.frames.slice(3).map((e) => (e.body.case === "wifiStatus" ? [e.body.value.state, e.body.value.ssid] : [e.body.case]));
    expect(out).toEqual([[WifiState.CONNECTING, "Lab"], ["error"], [WifiState.OFF, ""]]);
    expect(deck.wifiConfig).toBeUndefined();
  });

  it("set-up over USB, then a second link over Wi-Fi; sends go on the best link; never a secret in logs", async () => {
    const lines: string[] = [];
    const hostLog: string[] = [];
    const host = await startHost({
      keys: new Map(),
      layout: LAYOUT,
      provision: { ssid: "Lab", password: "pw-do-not-log" },
      onEnvelope: (dir, e, t) => lines.push(`${Transport[t]} ${dir} ${envelopeForLog(e)}`),
      onLog: (l) => hostLog.push(l),
    });
    const deck = newDeck({ linkKey: undefined, autoWifi: true, onEnvelope: (dir, e, t) => lines.push(`deck ${Transport[t]} ${dir} ${envelopeForLog(e)}`) });
    usbPair(deck, host);
    await host.waitForLink(Transport.WIFI, 3000);
    await waitFor(deck, { revision: 42 });
    while (!deck.links.every((l) => l.ready)) await sleep(10);
    expect(deck.links.map((l) => [l.transport, l.ready])).toEqual([
      [Transport.USB, true],
      [Transport.WIFI, true],
    ]);
    const statuses = host.received.filter((e) => e.body.case === "wifiStatus").map((e) => (e.body.value as { state: WifiState }).state);
    await sleep(20);
    expect(statuses.slice(-3)).toEqual([WifiState.CONNECTING, WifiState.SEARCHING_HOST, WifiState.CONNECTED]);
    expect(lines.filter((l) => l.startsWith("WIFI in") && l.includes('"hello"'))[0]).toContain('"seq":1');
    expect(lines.filter((l) => l.includes("wifiStatus")).every((l) => l.includes("USB"))).toBe(true);
    expect(lines.filter((l) => l.includes("layoutBegin")).every((l) => l.includes("USB"))).toBe(true);
    expect(hostLog.some((l) => l.startsWith("deck log: I ("))).toBe(true);

    deck.press("k4");
    deck.press("stop");
    expect(lines.filter((l) => l.includes("keyEvent")).every((l) => l.startsWith("deck USB"))).toBe(true);
    deck.links.find((l) => l.transport === Transport.USB)!.port.close(); // no-op for USB; unplug instead:
    deck.linkLost(deck.links.find((l) => l.transport === Transport.USB)!);
    deck.press("stop");
    await sleep(30);
    expect(lines.filter((l) => l.startsWith("deck WIFI out") && l.includes("keyEvent")).length).toBe(2);

    const all = [...lines, ...hostLog].join("\n");
    expect(all).not.toContain("pw-do-not-log");
    const key = (host as unknown as { keys: Map<string, Uint8Array> }).keys.get(DECK_ID)!;
    expect(all).not.toContain(Buffer.from(key).toString("base64"));
    expect(all).not.toContain(toHex(key));
  });

  it("redacts password and key of the golden WifiConfig", () => {
    const text = envelopeForLog(fixture("wifi_config"));
    expect(text).toContain('"ssid":"Büro-WLAN"');
    expect(text).not.toContain("example only");
    expect(text).not.toContain("AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=");
  });
});

describe("device id", () => {
  it("is dp- and 12 lowercase hex digits; virtual ids are stable and locally administered", () => {
    const id = virtualDeviceId("esp32-2424s012", 1);
    expect(isDeviceId(id)).toBe(true);
    expect(id.startsWith("dp-02")).toBe(true);
    expect(virtualDeviceId("esp32-2424s012", 1)).toBe(id);
    expect(virtualDeviceId("esp32-2424s012", 2)).not.toBe(id);
    for (const bad of ["vd-esp32", "dp-A1B2C3D4E5F6", "dp-a1b2c3d4e5f", "dp-a1b2c3d4e5f6a"]) {
      expect(() => helloFromBoard(loadBoard("esp32-2424s012"), { deviceId: bad })).toThrow(/device id/);
    }
  });
});

describe("CLI", () => {
  const dir = mkdtempSync(join(tmpdir(), "vdeck-cli-"));
  const file = (name: string, text: string) => {
    const path = join(dir, name);
    writeFileSync(path, text);
    return path;
  };
  const keyFile = file("deck.key", `${toHex(KEY)}\n`);

  it("needs a key file or --insecure, refuses --insecure off loopback, never prints a key", async () => {
    const out: string[] = [];
    const run = (...args: string[]) => deckMain([...args, "--board", "esp32-2424s012", "--script", "x.json"], (l) => out.push(l));
    expect(await run("--url", "ws://192.0.2.1:8765/deck", "--insecure")).toBe(2);
    expect(await run("--url", "ws://127.0.0.1:8765/deck")).toBe(2);
    expect(await run("--url", "ws://192.0.2.1:8765/deck")).toBe(2);
    expect(await run("--url", "ws://127.0.0.1:8765/deck", "--insecure", "--key-file", keyFile)).toBe(2);
    const secret = "00112233445566778899aabbccddeeff0011223344556677";
    expect(await run("--url", "ws://127.0.0.1:8765/deck", "--key-file", file("short.key", secret))).toBe(2);
    expect(await run("--url", "ws://127.0.0.1:8765/deck", "--key-file", file("bad.key", `zz${secret}`))).toBe(2);
    expect(await run("--url", "ws://127.0.0.1:8765/deck", "--key-file", keyFile, "--device-id", "vd-1")).toBe(2);
    expect(out.join("\n")).not.toContain(secret);
    expect(await mockHostMain(["--insecure", "--listen", "0.0.0.0", "--port", "0"], () => {})).toBe(1);
    expect(await mockHostMain(["--key-file", keyFile, "--port", "0"], () => {})).toBe(2);
  });

  it("runs a script over the encrypted link with --key-file", async () => {
    const host = await startHost({ layout: LAYOUT });
    const script = file("s.json", JSON.stringify([{ expect: { layout: "desk" } }, { press: "k4" }, { press: "stop" }]));
    const out: string[] = [];
    const code = await deckMain(["--url", host.url, "--key-file", keyFile, "--device-id", DECK_ID, "--board", "esp32-2424s012", "--script", script], (l) => out.push(l));
    expect(code).toBe(0);
    expect((await host.take("keyEvent")).body.value.keyId).toBe("stop");
    expect(out.join("\n")).not.toContain(toHex(KEY));
  });
});

const hasPty = (() => {
  if (process.platform === "win32") return false;
  try {
    execFileSync("python3", ["-c", "import pty"]);
    return true;
  } catch {
    return false;
  }
})();

describe.skipIf(!hasPty)("pseudo terminal (deck --pty)", () => {
  it("runs a session through a real pty with log lines between frames", async () => {
    const pty = await createPty();
    cleanup.push(() => pty.close());
    const deck = newDeck();
    const usb = deck.attachUsb((b) => pty.write(b));
    pty.onData((b) => usb.push(b));
    const hostLog: string[] = [];
    const host = await startHost({ layout: LAYOUT, onLog: (l) => hostLog.push(l) });
    await host.openSerial(pty.path);
    await waitFor(deck, { revision: 42 }, 5000);
    deck.press("k4");
    deck.press("stop");
    expect((await host.take("keyEvent", 3000)).body.value.keyId).toBe("stop");
    expect(hostLog.some((l) => l.includes("deck log: I (") && l.includes("link usb: session started"))).toBe(true);
  });

  it("CLI: --pty prints the path and passes a script once an app opens it", async () => {
    const host = await startHost({ layout: LAYOUT });
    const script = join(mkdtempSync(join(tmpdir(), "vdeck-pty-")), "s.json");
    writeFileSync(script, JSON.stringify([{ expect: { layout: "desk" } }, { press: "k4" }, { press: "stop" }]));
    let path: string | undefined;
    const run = deckMain(["--pty", "--board", "esp32-2424s012", "--script", script], (l) => {
      if (l.startsWith("pty: ")) path = l.slice(5);
    });
    while (!path) await sleep(20);
    await host.openSerial(path);
    expect(await run).toBe(0);
    expect((await host.take("keyEvent", 3000)).body.value.keyId).toBe("stop");
  });
});
