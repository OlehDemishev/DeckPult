// USB framing (docs/LINK.md, "USB"): 0x00 COBS(envelope | CRC-32 LE) 0x00, mixed with plain-text log lines.
// Browser-safe (Web Serial in deck-web may reuse it).
import { MAX_ENVELOPE_BYTES } from "./timing.js";

const CRC_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    table[n] = c >>> 0;
  }
  return table;
})();

/** CRC-32, IEEE (zlib). */
export function crc32(bytes: Uint8Array, start = 0, end = bytes.length): number {
  let crc = 0xffffffff;
  for (let i = start; i < end; i++) crc = CRC_TABLE[(crc ^ bytes[i]!) & 0xff]! ^ (crc >>> 8);
  return (crc ^ 0xffffffff) >>> 0;
}

/** Standard COBS without the trailing zero. */
export function cobsEncode(data: Uint8Array): Uint8Array {
  const out = new Uint8Array(cobsMaxEncodedLength(data.length));
  let codeAt = 0;
  let o = 1;
  let code = 1;
  for (let i = 0; i < data.length; i++) {
    const byte = data[i]!;
    if (byte === 0) {
      out[codeAt] = code;
      codeAt = o++;
      code = 1;
      continue;
    }
    out[o++] = byte;
    code++;
    if (code === 0xff && i !== data.length - 1) {
      out[codeAt] = code;
      codeAt = o++;
      code = 1;
    }
  }
  out[codeAt] = code;
  return out.subarray(0, o);
}

export function cobsMaxEncodedLength(n: number): number {
  return n + Math.floor(n / 254) + 1;
}

/**
 * Decodes one COBS piece (no zero bytes inside) into `out`; returns the decoded length, or -1 when the piece is not
 * valid COBS or does not fit into `out`.
 */
export function cobsDecodeInto(piece: Uint8Array, length: number, out: Uint8Array): number {
  let i = 0;
  let o = 0;
  while (i < length) {
    const code = piece[i++]!;
    if (code === 0) return -1;
    const end = i + code - 1;
    if (end > length || o + (code - 1) > out.length) return -1;
    for (; i < end; i++) {
      const byte = piece[i]!;
      if (byte === 0) return -1;
      out[o++] = byte;
    }
    if (code !== 0xff && i < length) {
      if (o >= out.length) return -1;
      out[o++] = 0;
    }
  }
  return o;
}

/** One frame for the wire: 0x00 COBS(envelope | CRC-32 LE) 0x00. */
export function encodeUsbFrame(envelope: Uint8Array): Uint8Array {
  if (envelope.length > MAX_ENVELOPE_BYTES) throw new Error(`envelope of ${envelope.length} bytes is over the limit`);
  const body = new Uint8Array(envelope.length + 4);
  body.set(envelope);
  new DataView(body.buffer).setUint32(envelope.length, crc32(envelope), true);
  const encoded = cobsEncode(body);
  const frame = new Uint8Array(encoded.length + 2);
  frame.set(encoded, 1);
  return frame;
}

/** Longest piece that can still be a frame; anything longer is log text and is never buffered whole. */
export const MAX_USB_PIECE = cobsMaxEncodedLength(MAX_ENVELOPE_BYTES + 4);

export interface UsbFrameHandlers {
  /** A valid frame: the envelope bytes (a fresh copy). */
  envelope(bytes: Uint8Array): void;
  /** Bytes that are not a frame (log text, garbage, broken frames), in stream order. */
  text?(bytes: Uint8Array): void;
}

/**
 * Streaming splitter: feed it any chunks of the serial stream. Memory is fixed: one piece buffer of MAX_USB_PIECE
 * bytes and one decode buffer, allocated once. A longer piece is passed on as text as it streams by.
 */
export class UsbFrameReader {
  private readonly piece = new Uint8Array(MAX_USB_PIECE);
  private readonly decoded = new Uint8Array(MAX_ENVELOPE_BYTES + 4);
  private length = 0;
  private overflow = false; // current piece is already known to be text

  constructor(private readonly handlers: UsbFrameHandlers) {}

  push(chunk: Uint8Array): void {
    let start = 0;
    for (let i = 0; i < chunk.length; i++) {
      if (chunk[i] !== 0) continue;
      this.append(chunk, start, i);
      this.endPiece();
      start = i + 1;
    }
    this.append(chunk, start, chunk.length);
  }

  /** Bytes of the current, unterminated piece (e.g. a log line still waiting for the next zero byte). */
  get buffered(): number {
    return this.length;
  }

  private append(chunk: Uint8Array, start: number, end: number): void {
    if (start >= end) return;
    if (this.overflow) {
      this.handlers.text?.(chunk.slice(start, end));
      return;
    }
    const room = this.piece.length - this.length;
    if (end - start <= room) {
      this.piece.set(chunk.subarray(start, end), this.length);
      this.length += end - start;
      return;
    }
    // Too long for a frame: what is buffered and everything up to the next zero is text.
    this.overflow = true;
    this.handlers.text?.(this.piece.slice(0, this.length));
    this.length = 0;
    this.handlers.text?.(chunk.slice(start, end));
  }

  private endPiece(): void {
    const length = this.length;
    const overflow = this.overflow;
    this.length = 0;
    this.overflow = false;
    if (overflow || length === 0) return;
    const n = cobsDecodeInto(this.piece, length, this.decoded);
    if (n >= 4) {
      const crc = new DataView(this.decoded.buffer).getUint32(n - 4, true);
      if (crc === crc32(this.decoded, 0, n - 4)) {
        this.handlers.envelope(this.decoded.slice(0, n - 4));
        return;
      }
    }
    this.handlers.text?.(this.piece.slice(0, length));
  }
}
