// Tuya's local protocol, versions 3.3, 3.4 and 3.5 (D-067): frames, encryption and what the messages say.
//
// Tuya does not document it. The formats follow tinytuya (MIT, github.com/jasonacox/tinytuya); no code of it is used.
import { createCipheriv, createDecipheriv, createHash, createHmac, randomBytes, timingSafeEqual } from "node:crypto";

export type TuyaVersion = "3.3" | "3.4" | "3.5";
export const TUYA_VERSIONS: readonly TuyaVersion[] = ["3.3", "3.4", "3.5"];
export const isTuyaVersion = (v: unknown): v is TuyaVersion => TUYA_VERSIONS.includes(v as TuyaVersion);

export const CMD = {
  sessionStart: 0x03,
  sessionResponse: 0x04,
  sessionFinish: 0x05,
  control: 0x07,
  status: 0x08,
  heartbeat: 0x09,
  query: 0x0a,
  controlNew: 0x0d,
  queryNew: 0x10,
  discover: 0x25,
} as const;

/** Commands that go without the "3.x" header in front of the payload. */
const BARE: ReadonlySet<number> = new Set([
  CMD.sessionStart, CMD.sessionResponse, CMD.sessionFinish, CMD.heartbeat, CMD.query, CMD.queryNew, CMD.discover,
]);

const OLD = { prefix: 0x000055aa, suffix: 0x0000aa55, header: 16 };
const GCM = { prefix: 0x00006699, suffix: 0x00009966, header: 18 };
const VERSION_HEADER = 15;
/** Nothing a lamp says is near this long: a longer length means the stream is out of step. */
const MAX_FRAME = 64 * 1024;

const CRC32_TABLE = (() => {
  const t = new Uint32Array(256);
  for (let i = 0; i < 256; i++) {
    let c = i;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    t[i] = c >>> 0;
  }
  return t;
})();

export function crc32(buf: Uint8Array): number {
  let c = 0xffffffff;
  for (let i = 0; i < buf.length; i++) c = CRC32_TABLE[(c ^ buf[i]!) & 0xff]! ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

export function ecbEncrypt(data: Uint8Array, key: Buffer, pad = true): Buffer {
  const c = createCipheriv("aes-128-ecb", key, null).setAutoPadding(pad);
  return Buffer.concat([c.update(data), c.final()]);
}

export function ecbDecrypt(data: Uint8Array, key: Buffer): Buffer {
  const d = createDecipheriv("aes-128-ecb", key, null);
  return Buffer.concat([d.update(data), d.final()]);
}

const hmac = (key: Buffer, data: Uint8Array) => createHmac("sha256", key).update(data).digest();

/** Packs one message. `key`: the local key, or the session key once there is one (3.4 and 3.5). */
export function encodeFrame(version: TuyaVersion, key: Buffer, seq: number, cmd: number, payload: Uint8Array | string): Buffer {
  const versionHeader = BARE.has(cmd) ? Buffer.alloc(0) : Buffer.concat([Buffer.from(version), Buffer.alloc(12)]);
  const plain = Buffer.from(payload as string);
  if (version === "3.5") return encodeGcm(key, seq, cmd, Buffer.concat([versionHeader, plain]));

  const body = version === "3.4" ? ecbEncrypt(Buffer.concat([versionHeader, plain]), key) : Buffer.concat([versionHeader, ecbEncrypt(plain, key)]);
  const head = Buffer.alloc(OLD.header);
  head.writeUInt32BE(OLD.prefix, 0);
  head.writeUInt32BE(seq >>> 0, 4);
  head.writeUInt32BE(cmd, 8);
  const sumLength = version === "3.4" ? 32 : 4;
  head.writeUInt32BE(body.length + sumLength + 4, 12);
  const signed = Buffer.concat([head, body]);
  const tail = Buffer.alloc(sumLength + 4);
  if (version === "3.4") hmac(key, signed).copy(tail);
  else tail.writeUInt32BE(crc32(signed), 0);
  tail.writeUInt32BE(OLD.suffix, sumLength);
  return Buffer.concat([signed, tail]);
}

export function encodeGcm(key: Buffer, seq: number, cmd: number, plain: Uint8Array): Buffer {
  const head = Buffer.alloc(GCM.header);
  head.writeUInt32BE(GCM.prefix, 0);
  head.writeUInt32BE(seq >>> 0, 6);
  head.writeUInt32BE(cmd, 10);
  head.writeUInt32BE(12 + plain.length + 16, 14);
  const iv = randomBytes(12);
  const c = createCipheriv("aes-128-gcm", key, iv).setAAD(head.subarray(4));
  const body = Buffer.concat([c.update(plain), c.final()]);
  const tail = Buffer.alloc(4);
  tail.writeUInt32BE(GCM.suffix, 0);
  return Buffer.concat([head, iv, body, c.getAuthTag(), tail]);
}

export interface RawFrame {
  gcm: boolean;
  seq: number;
  cmd: number;
  bytes: Buffer;
}

/** Cuts a TCP stream into frames. */
export class FrameReader {
  private buffer: Buffer = Buffer.alloc(0);

  push(chunk: Uint8Array): RawFrame[] {
    this.buffer = Buffer.concat([this.buffer, chunk]);
    const frames: RawFrame[] = [];
    for (;;) {
      const start = nextPrefix(this.buffer);
      if (start < 0) {
        this.buffer = this.buffer.subarray(Math.max(0, this.buffer.length - 3)); // Half a prefix may be at the end.
        return frames;
      }
      this.buffer = this.buffer.subarray(start);
      const gcm = this.buffer.readUInt32BE(0) === GCM.prefix;
      const header = gcm ? GCM.header : OLD.header;
      if (this.buffer.length < header) return frames;
      const length = this.buffer.readUInt32BE(header - 4);
      if (length > MAX_FRAME) {
        this.buffer = this.buffer.subarray(4);
        continue;
      }
      const total = header + length + (gcm ? 4 : 0);
      if (this.buffer.length < total) return frames;
      frames.push({
        gcm,
        seq: this.buffer.readUInt32BE(gcm ? 6 : 4),
        cmd: this.buffer.readUInt32BE(gcm ? 10 : 8),
        bytes: Buffer.from(this.buffer.subarray(0, total)),
      });
      this.buffer = this.buffer.subarray(total);
    }
  }
}

function nextPrefix(b: Buffer): number {
  for (let i = 0; i + 4 <= b.length; i++) {
    const v = b.readUInt32BE(i);
    if (v === OLD.prefix || v === GCM.prefix) return i;
  }
  return -1;
}

/** The decrypted payload of a frame from a device, without return code and version header. Throws if it does not verify. */
export function decodeFrame(version: TuyaVersion, key: Buffer, frame: RawFrame): { code: number; payload: Buffer } {
  if (frame.gcm !== (version === "3.5")) throw new Error("another version's frame");
  if (frame.gcm) {
    const plain = decodeGcm(key, frame.bytes);
    // A device puts four bytes of return code first: text and version headers never start with zeros.
    const coded = plain.length === 52 || (plain.length >= 4 && plain[0] === 0 && plain[1] === 0 && plain[2] === 0);
    return { code: coded ? plain.readUInt32BE(0) : 0, payload: withoutVersion(coded ? plain.subarray(4) : plain) };
  }
  const { bytes } = frame;
  const sumLength = version === "3.4" ? 32 : 4;
  const end = bytes.length - 4 - sumLength;
  if (end < OLD.header) throw new Error("frame too short");
  const signed = bytes.subarray(0, end);
  const sum = bytes.subarray(end, end + sumLength);
  const good = version === "3.4" ? timingSafeEqual(hmac(key, signed), sum) : crc32(signed) === sum.readUInt32BE(0);
  if (!good) throw new Error("checksum does not match");
  let body = bytes.subarray(OLD.header, end);
  // Encrypted blocks are 16 bytes, a version header 15: what is over is the return code.
  let code = 0;
  if (body.length % 16 === 4 || body.length % 16 === 3) {
    code = body.readUInt32BE(0);
    body = body.subarray(4);
  }
  if (body.length === 0) return { code, payload: body };
  if (version === "3.3") return { code, payload: ecbDecrypt(withoutVersion(body), key) };
  return { code, payload: withoutVersion(ecbDecrypt(body, key)) };
}

export function decodeGcm(key: Buffer, bytes: Buffer): Buffer {
  const end = bytes.length - 4 - 16;
  const d = createDecipheriv("aes-128-gcm", key, bytes.subarray(GCM.header, GCM.header + 12));
  d.setAAD(bytes.subarray(4, GCM.header)).setAuthTag(bytes.subarray(end, end + 16));
  return Buffer.concat([d.update(bytes.subarray(GCM.header + 12, end)), d.final()]);
}

const withoutVersion = (b: Buffer) => (b.length >= VERSION_HEADER && /^3\.\d$/.test(b.toString("latin1", 0, 3)) ? b.subarray(VERSION_HEADER) : b);

// ---- Session key (3.4 and 3.5) -------------------------------------------------------------------------------------

/** What the device has to send back to prove that it has the local key, and what we answer. */
export const proof = (localKey: Buffer, nonce: Uint8Array) => hmac(localKey, nonce);

export function sessionKey(version: "3.4" | "3.5", localKey: Buffer, ours: Buffer, theirs: Buffer): Buffer {
  const mixed = Buffer.from(ours.map((b, i) => b ^ theirs[i]!));
  if (version === "3.4") return ecbEncrypt(mixed, localKey, false);
  const c = createCipheriv("aes-128-gcm", localKey, ours.subarray(0, 12));
  return Buffer.concat([c.update(mixed), c.final()]);
}

// ---- Data points ---------------------------------------------------------------------------------------------------

export type Dps = Record<string, unknown>;

/** The data points in a message, or null: heartbeats and acknowledgements have none. */
export function dpsOf(payload: Buffer): Dps | null {
  const text = payload.toString("utf8");
  const start = text.indexOf("{");
  if (start < 0) return null;
  try {
    const json = JSON.parse(text.slice(start, text.lastIndexOf("}") + 1)) as { dps?: Dps; data?: { dps?: Dps } };
    const dps = json.dps ?? json.data?.dps;
    return dps && typeof dps === "object" ? dps : null;
  } catch {
    return null;
  }
}

export function controlMessage(version: TuyaVersion, id: string, dps: Dps, seconds: number): { cmd: number; payload: string } {
  return version === "3.3"
    ? { cmd: CMD.control, payload: JSON.stringify({ devId: id, uid: id, t: String(seconds), dps }) }
    : { cmd: CMD.controlNew, payload: JSON.stringify({ protocol: 5, t: seconds, data: { dps } }) };
}

export function queryMessage(version: TuyaVersion, id: string, seconds: number): { cmd: number; payload: string } {
  return version === "3.3"
    ? { cmd: CMD.query, payload: JSON.stringify({ gwId: id, devId: id, uid: id, t: String(seconds) }) }
    : { cmd: CMD.queryNew, payload: "{}" };
}

/** Some 3.3 devices refuse the normal query ("data unvalid") and want the data points by name. */
export function namedQueryMessage(id: string, seconds: number): { cmd: number; payload: string } {
  const dps = Object.fromEntries(["1", "2", "3", "4", "5", "20", "21", "22", "23", "24"].map((k) => [k, null]));
  return { cmd: CMD.controlNew, payload: JSON.stringify({ devId: id, uid: id, t: String(seconds), dps }) };
}

// ---- Announcements on the network (UDP) ----------------------------------------------------------------------------

/** Not a secret: the same for every Tuya device and app. */
const ANNOUNCE_KEY = createHash("md5").update("yGAdlopoPVldABfn").digest();

export interface Announcement {
  id: string;
  ip: string;
  version: string;
}

/** What a device says about itself, or null for anything else on that port. */
export function readAnnouncement(message: Buffer): Announcement | null {
  try {
    let text: string;
    if (message.readUInt32BE(0) === GCM.prefix) text = decodeGcm(ANNOUNCE_KEY, message).toString("utf8");
    else {
      const body = message.readUInt32BE(0) === OLD.prefix ? message.subarray(20, message.length - 8) : message;
      text = (body[0] === 0x7b ? body : ecbDecrypt(body, ANNOUNCE_KEY)).toString("utf8");
    }
    const json = JSON.parse(text.slice(text.indexOf("{"), text.lastIndexOf("}") + 1)) as Record<string, unknown>;
    const { gwId, ip, version } = json;
    return typeof gwId === "string" && gwId && typeof ip === "string" && ip ? { id: gwId, ip, version: String(version ?? "") } : null;
  } catch {
    return null;
  }
}

/** Asks 3.5 devices to announce themselves. */
export const discoverMessage = (ownIp: string) => encodeGcm(ANNOUNCE_KEY, 0, CMD.discover, Buffer.from(JSON.stringify({ from: "app", ip: ownIp })));
