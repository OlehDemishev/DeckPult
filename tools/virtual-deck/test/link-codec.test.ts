// The link codecs against the golden vectors of tests/link-vectors.json (docs/LINK.md), plus broken input.
import { readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";
import { fromHex, toHex } from "../src/link/bytes.js";
import { MAX_ENVELOPE_BYTES } from "../src/link/timing.js";
import { cobsEncode, crc32, encodeUsbFrame, MAX_USB_PIECE, UsbFrameReader } from "../src/link/usb.js";
import {
  deriveWifiKey,
  encodeDeckHandshake,
  encodeHostHandshake,
  MAX_WIFI_PACKET,
  parseDeckHandshake,
  parseHostHandshake,
  sealPacket,
  WifiCipher,
  WifiRejected,
} from "../src/link/wifi.js";

interface Vectors {
  usb: { frames: { name: string; payload: string; frame: string }[]; stream: { bytes: string; envelopes: string[] } };
  wifi: {
    deviceId: string;
    linkKey: string;
    nonceDeck: string;
    nonceHost: string;
    deckHello: string;
    hostHello: string;
    keyDeckToHost: string;
    keyHostToDeck: string;
    deckToHost: { counter: number; envelope: string; packet: string }[];
    hostToDeck: { counter: number; envelope: string; packet: string }[];
  };
}
const V = JSON.parse(readFileSync(new URL("../../../tests/link-vectors.json", import.meta.url), "utf8")) as Vectors;
const W = V.wifi;

/** Runs a reader over `chunks` and collects envelopes and text, both as hex. */
function read(chunks: Uint8Array[]) {
  const envelopes: string[] = [];
  const text: number[] = [];
  const reader = new UsbFrameReader({ envelope: (b) => envelopes.push(toHex(b)), text: (b) => text.push(...b) });
  let maxBuffered = 0;
  for (const c of chunks) {
    reader.push(c);
    maxBuffered = Math.max(maxBuffered, reader.buffered);
  }
  return { envelopes, text: new Uint8Array(text), maxBuffered };
}

/** A frame around arbitrary bytes, without encodeUsbFrame's size check. */
const rawFrame = (payload: Uint8Array) => {
  const body = new Uint8Array(payload.length + 4);
  body.set(payload);
  new DataView(body.buffer).setUint32(payload.length, crc32(payload), true);
  const cobs = cobsEncode(body);
  const out = new Uint8Array(cobs.length + 2);
  out.set(cobs, 1);
  return out;
};

describe("USB frames (golden vectors)", () => {
  it.each(V.usb.frames.map((f) => [f.name, f] as const))("%s: encodes to the frame and decodes back", (_, f) => {
    expect(toHex(encodeUsbFrame(fromHex(f.payload)))).toBe(f.frame);
    expect(read([fromHex(f.frame)]).envelopes).toEqual([f.payload]);
  });

  it("splits the mixed stream into the envelopes and log text, whatever the chunking", () => {
    const bytes = fromHex(V.usb.stream.bytes);
    const whole = read([bytes]);
    expect(whole.envelopes).toEqual(V.usb.stream.envelopes);
    const text = new TextDecoder().decode(whole.text);
    expect(text).toContain("boot log line\n");
    expect(text).toContain("log between frames\n");
    // byte by byte, and in uneven chunks
    expect(read(Array.from(bytes, (b) => new Uint8Array([b]))).envelopes).toEqual(V.usb.stream.envelopes);
    const chunks: Uint8Array[] = [];
    for (let i = 0, n = 1; i < bytes.length; i += n, n = (n * 7) % 23 + 1) chunks.push(bytes.subarray(i, i + n));
    expect(read(chunks).envelopes).toEqual(V.usb.stream.envelopes);
  });
});

describe("USB frames (broken input)", () => {
  const ping = fromHex(V.usb.frames[0]!.frame);
  const pingPayload = V.usb.frames[0]!.payload;

  it("treats garbage, a broken CRC and truncated COBS as text and still finds the next frame", () => {
    const corrupt = ping.slice();
    corrupt[5]! ^= 0x40;
    const truncated = ping.slice(0, 8); // cut mid-frame, then a new frame starts
    const garbage = new Uint8Array(500).map((_, i) => (i * 37 + 11) % 256 || 1);
    const r = read([garbage, corrupt, truncated, ping]);
    expect(r.envelopes).toEqual([pingPayload]);
    expect(r.text.length).toBeGreaterThan(500);
  });

  it("accepts an envelope of exactly 33 024 bytes", () => {
    const big = new Uint8Array(MAX_ENVELOPE_BYTES).fill(7);
    expect(read([encodeUsbFrame(big)]).envelopes).toEqual([toHex(big)]);
  });

  it("drops a longer one without buffering it, and finds the next frame", () => {
    const tooBig = rawFrame(new Uint8Array(MAX_ENVELOPE_BYTES + 1).fill(7));
    const r = read([tooBig.subarray(0, 1000), tooBig.subarray(1000), ping]);
    expect(r.envelopes).toEqual([pingPayload]);
    expect(r.maxBuffered).toBeLessThanOrEqual(MAX_USB_PIECE);
    expect(() => encodeUsbFrame(new Uint8Array(MAX_ENVELOPE_BYTES + 1))).toThrow(/limit/);
  });

  it("passes an endless log line through as text with bounded memory", () => {
    const line = new Uint8Array(10_000).fill(0x41);
    const chunks = Array.from({ length: 20 }, () => line);
    const r = read([...chunks, ping]);
    expect(r.envelopes).toEqual([pingPayload]);
    expect(r.text.length).toBe(200_000);
    expect(r.maxBuffered).toBeLessThanOrEqual(MAX_USB_PIECE);
  });

  it("ignores empty pieces (runs of zero bytes)", () => {
    expect(read([new Uint8Array(10), ping, new Uint8Array(3), ping]).envelopes).toEqual([pingPayload, pingPayload]);
  });
});

describe("Wi-Fi handshake and packets (golden vectors)", () => {
  const key = fromHex(W.linkKey);
  const nd = fromHex(W.nonceDeck);
  const nh = fromHex(W.nonceHost);

  it("encodes and parses both handshake messages", () => {
    expect(toHex(encodeDeckHandshake(W.deviceId, nd))).toBe(W.deckHello);
    expect(toHex(encodeHostHandshake(nh))).toBe(W.hostHello);
    const parsed = parseDeckHandshake(fromHex(W.deckHello));
    expect(parsed.deviceId).toBe(W.deviceId);
    expect(toHex(parsed.nonceDeck)).toBe(W.nonceDeck);
    expect(toHex(parseHostHandshake(fromHex(W.hostHello)))).toBe(W.nonceHost);
  });

  it("derives both direction keys", async () => {
    expect(toHex(await deriveWifiKey(key, nd, nh, "deck-to-host", W.deviceId))).toBe(W.keyDeckToHost);
    expect(toHex(await deriveWifiKey(key, nd, nh, "host-to-deck", W.deviceId))).toBe(W.keyHostToDeck);
  });

  it("seals every packet with its counter", async () => {
    for (const p of W.deckToHost) expect(toHex(await sealPacket(fromHex(W.keyDeckToHost), p.counter, fromHex(p.envelope)))).toBe(p.packet);
    for (const p of W.hostToDeck) expect(toHex(await sealPacket(fromHex(W.keyHostToDeck), p.counter, fromHex(p.envelope)))).toBe(p.packet);
  });

  it("runs both ends of the channel: deck and host produce and accept the golden packets", async () => {
    const deck = await WifiCipher.create("deck", key, W.deviceId, nd, nh);
    const host = await WifiCipher.create("host", key, W.deviceId, nd, nh);
    const sealed = await Promise.all(W.deckToHost.map((p) => deck.seal(fromHex(p.envelope))));
    expect(sealed.map(toHex)).toEqual(W.deckToHost.map((p) => p.packet));
    for (const p of W.deckToHost) expect(toHex(await host.open(fromHex(p.packet)))).toBe(p.envelope);
    const back = await Promise.all(W.hostToDeck.map((p) => host.seal(fromHex(p.envelope))));
    expect(back.map(toHex)).toEqual(W.hostToDeck.map((p) => p.packet));
    for (const p of W.hostToDeck) expect(toHex(await deck.open(fromHex(p.packet)))).toBe(p.envelope);
  });
});

describe("Wi-Fi channel (broken input)", () => {
  const key = fromHex(W.linkKey);
  const nd = fromHex(W.nonceDeck);
  const nh = fromHex(W.nonceHost);
  const [p0, p1] = W.deckToHost.map((p) => fromHex(p.packet)) as [Uint8Array, Uint8Array];
  const host = (k = key, id = W.deviceId) => WifiCipher.create("host", k, id, nd, nh);

  it("rejects a wrong key, another device id and other nonces", async () => {
    const other = key.slice();
    other[0]! ^= 1;
    await expect((await host(other)).open(p0)).rejects.toBeInstanceOf(WifiRejected);
    await expect((await host(key, "dp-a1b2c3d4e5f7")).open(p0)).rejects.toBeInstanceOf(WifiRejected);
    const swapped = await WifiCipher.create("host", key, W.deviceId, nh, nd);
    await expect(swapped.open(p0)).rejects.toBeInstanceOf(WifiRejected);
  });

  it("rejects a replayed packet and stays dead afterwards", async () => {
    const h = await host();
    await h.open(p0);
    await expect(h.open(p0)).rejects.toBeInstanceOf(WifiRejected);
    await expect(h.open(p1)).rejects.toBeInstanceOf(WifiRejected); // would have been valid next
  });

  it("rejects reordered, truncated, flipped and oversized packets", async () => {
    await expect((await host()).open(p1)).rejects.toBeInstanceOf(WifiRejected);
    await expect((await host()).open(p0.subarray(0, p0.length - 1))).rejects.toBeInstanceOf(WifiRejected);
    await expect((await host()).open(p0.subarray(0, 15))).rejects.toBeInstanceOf(WifiRejected);
    const flipped = p0.slice();
    flipped[3]! ^= 0x80;
    await expect((await host()).open(flipped)).rejects.toBeInstanceOf(WifiRejected);
    await expect((await host()).open(new Uint8Array(MAX_WIFI_PACKET + 1))).rejects.toBeInstanceOf(WifiRejected);
  });

  it("rejects malformed handshakes", () => {
    const good = fromHex(W.deckHello);
    const bad = [
      good.subarray(0, good.length - 1), // short nonce
      new Uint8Array([...good, 0]), // trailing byte
      new Uint8Array([0x44, 0x50, 0x57, 0x32, ...good.subarray(4)]), // DPW2
      new Uint8Array([0x44, 0x50, 0x57, 0x31, 0, ...nd]), // empty device id
      new Uint8Array([0x44, 0x50, 0x57, 0x31]),
    ];
    for (const b of bad) expect(() => parseDeckHandshake(b)).toThrow(WifiRejected);
    expect(() => parseHostHandshake(fromHex(W.hostHello).subarray(1))).toThrow(WifiRejected);
    expect(() => parseHostHandshake(new Uint8Array([...fromHex(W.hostHello), 1]))).toThrow(WifiRejected);
  });
});
