// Wi-Fi secure channel (docs/LINK.md, "Handshake and encryption"): DPW1 handshake, HKDF-SHA256, AES-256-GCM packets
// with a per-direction counter. WebCrypto only, so it runs in browsers (deck-web) and in Node >= 22 alike.
import { concatBytes, copyBytes, SerialQueue } from "./bytes.js";
import { MAX_ENVELOPE_BYTES } from "./timing.js";

export const WIFI_MAGIC = new Uint8Array([0x44, 0x50, 0x57, 0x31]); // "DPW1"
export const WIFI_NONCE_BYTES = 32;
export const LINK_KEY_BYTES = 32;
export const GCM_TAG_BYTES = 16;
export const WIFI_PATH = "/deck";
/** The largest packet a receiver accepts: the largest envelope plus the tag. */
export const MAX_WIFI_PACKET = MAX_ENVELOPE_BYTES + GCM_TAG_BYTES;

export type WifiDirection = "deck-to-host" | "host-to-deck";
export type WifiRole = "deck" | "host";

/** A deck id: "dp-" + the chip's MAC in 12 lowercase hex digits. */
export const DEVICE_ID_PATTERN = /^dp-[0-9a-f]{12}$/;
export const isDeviceId = (id: string): boolean => DEVICE_ID_PATTERN.test(id);

const ascii = (text: string) => new TextEncoder().encode(text);

function startsWithMagic(bytes: Uint8Array): boolean {
  return bytes.length >= 4 && WIFI_MAGIC.every((b, i) => bytes[i] === b);
}

/** Thrown for anything that must end the connection. Carries no detail for the other side. */
export class WifiRejected extends Error {}

export function randomNonce(): Uint8Array<ArrayBuffer> {
  return crypto.getRandomValues(new Uint8Array(WIFI_NONCE_BYTES));
}

/** deck -> host: "DPW1" | len(device_id) | device_id | nonce_d */
export function encodeDeckHandshake(deviceId: string, nonceDeck: Uint8Array): Uint8Array<ArrayBuffer> {
  const id = ascii(deviceId);
  if (id.length < 1 || id.length > 255) throw new Error("device_id must be 1..255 bytes");
  if (nonceDeck.length !== WIFI_NONCE_BYTES) throw new Error("nonce must be 32 bytes");
  return concatBytes(WIFI_MAGIC, new Uint8Array([id.length]), id, nonceDeck);
}

/** Parses the deck's handshake; throws WifiRejected when it is malformed in any way. */
export function parseDeckHandshake(bytes: Uint8Array): { deviceId: string; nonceDeck: Uint8Array } {
  if (!startsWithMagic(bytes) || bytes.length < 5) throw new WifiRejected("malformed handshake");
  const n = bytes[4]!;
  if (n === 0 || bytes.length !== 5 + n + WIFI_NONCE_BYTES) throw new WifiRejected("malformed handshake");
  const idBytes = bytes.subarray(5, 5 + n);
  if (idBytes.some((b) => b < 0x21 || b > 0x7e)) throw new WifiRejected("malformed handshake");
  return { deviceId: new TextDecoder().decode(idBytes), nonceDeck: bytes.slice(5 + n) };
}

/** host -> deck: "DPW1" | nonce_h */
export function encodeHostHandshake(nonceHost: Uint8Array): Uint8Array<ArrayBuffer> {
  if (nonceHost.length !== WIFI_NONCE_BYTES) throw new Error("nonce must be 32 bytes");
  return concatBytes(WIFI_MAGIC, nonceHost);
}

export function parseHostHandshake(bytes: Uint8Array): Uint8Array {
  if (!startsWithMagic(bytes) || bytes.length !== 4 + WIFI_NONCE_BYTES) throw new WifiRejected("malformed handshake");
  return bytes.slice(4);
}

/** key(direction) = HKDF-SHA256(link_key, salt = nonce_d | nonce_h, info = "deckpult wifi v1 <direction> <device_id>"). */
export async function deriveWifiKey(
  linkKey: Uint8Array,
  nonceDeck: Uint8Array,
  nonceHost: Uint8Array,
  direction: WifiDirection,
  deviceId: string,
): Promise<Uint8Array> {
  if (linkKey.length !== LINK_KEY_BYTES) throw new Error("link key must be 32 bytes");
  const ikm = await crypto.subtle.importKey("raw", copyBytes(linkKey), "HKDF", false, ["deriveBits"]);
  const bits = await crypto.subtle.deriveBits(
    { name: "HKDF", hash: "SHA-256", salt: concatBytes(nonceDeck, nonceHost), info: ascii(`deckpult wifi v1 ${direction} ${deviceId}`) },
    ikm,
    256,
  );
  return new Uint8Array(bits);
}

function gcmNonce(counter: number): Uint8Array<ArrayBuffer> {
  const nonce = new Uint8Array(12);
  new DataView(nonce.buffer).setBigUint64(4, BigInt(counter), false);
  return nonce;
}

/** AES-256-GCM of one packet with a raw key (exported for golden-vector tests). */
export async function sealPacket(key: Uint8Array, counter: number, envelope: Uint8Array): Promise<Uint8Array> {
  const k = await crypto.subtle.importKey("raw", copyBytes(key), "AES-GCM", false, ["encrypt"]);
  return new Uint8Array(await crypto.subtle.encrypt({ name: "AES-GCM", iv: gcmNonce(counter), tagLength: 128 }, k, copyBytes(envelope)));
}

/**
 * Both directions of an established channel. Counters start at 0 and must match exactly: a replayed, reordered,
 * dropped, truncated, oversized or forged packet throws WifiRejected, after which the channel stays dead.
 */
export class WifiCipher {
  private sendCounter = 0;
  private receiveCounter = 0;
  private dead = false;
  private readonly sendQueue = new SerialQueue();
  private readonly receiveQueue = new SerialQueue();

  private constructor(
    private readonly sendKey: CryptoKey,
    private readonly receiveKey: CryptoKey,
  ) {}

  static async create(
    role: WifiRole,
    linkKey: Uint8Array,
    deviceId: string,
    nonceDeck: Uint8Array,
    nonceHost: Uint8Array,
  ): Promise<WifiCipher> {
    const raw = async (direction: WifiDirection, usage: KeyUsage) =>
      crypto.subtle.importKey("raw", copyBytes(await deriveWifiKey(linkKey, nonceDeck, nonceHost, direction, deviceId)), "AES-GCM", false, [usage]);
    const out: WifiDirection = role === "deck" ? "deck-to-host" : "host-to-deck";
    const into: WifiDirection = role === "deck" ? "host-to-deck" : "deck-to-host";
    return new WifiCipher(await raw(out, "encrypt"), await raw(into, "decrypt"));
  }

  /** Encrypts the next outgoing envelope. Results resolve in call order. */
  seal(envelope: Uint8Array): Promise<Uint8Array> {
    if (envelope.length > MAX_ENVELOPE_BYTES) return Promise.reject(new Error("envelope over the size limit"));
    const n = this.sendCounter++;
    const plain = copyBytes(envelope);
    return this.sendQueue.run(async () =>
      new Uint8Array(await crypto.subtle.encrypt({ name: "AES-GCM", iv: gcmNonce(n), tagLength: 128 }, this.sendKey, plain)),
    );
  }

  /** Decrypts the next incoming packet. Results resolve in call order; any failure kills the channel. */
  open(packet: Uint8Array): Promise<Uint8Array> {
    if (this.dead) return Promise.reject(new WifiRejected("channel closed"));
    if (packet.length < GCM_TAG_BYTES || packet.length > MAX_WIFI_PACKET) {
      this.dead = true;
      return Promise.reject(new WifiRejected("bad packet size"));
    }
    const n = this.receiveCounter++;
    const data = copyBytes(packet);
    return this.receiveQueue.run(async () => {
      if (this.dead) throw new WifiRejected("channel closed");
      try {
        return new Uint8Array(await crypto.subtle.decrypt({ name: "AES-GCM", iv: gcmNonce(n), tagLength: 128 }, this.receiveKey, data));
      } catch {
        this.dead = true;
        throw new WifiRejected("packet does not decrypt");
      }
    });
  }
}

/** True for ws(s)://localhost, 127.0.0.0/8 and [::1]: the only URLs on which the plain test link is allowed. */
export function isLoopbackUrl(url: string): boolean {
  let host: string;
  try {
    host = new URL(url).hostname;
  } catch {
    return false;
  }
  return host === "localhost" || host === "[::1]" || /^127(\.\d{1,3}){3}$/.test(host);
}
