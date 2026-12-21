// The deck's icon file "DPI1" (docs/EDITOR.md, "Icons"): a palette of up to 256 BGRA colours and one index per pixel.
import { hex, sha256 } from "./sha256";

export const MAX_SIDE = 128;
export const MAX_COLORS = 256;
const HEADER = 12;

/** RGBA palette entries (not premultiplied) and one palette index per pixel, rows from the top. */
export interface IndexedImage {
  width: number;
  height: number;
  palette: Array<[number, number, number, number]>;
  pixels: Uint8Array;
}

export function encodeIcon(img: IndexedImage): Uint8Array {
  const n = img.palette.length;
  if (img.width < 1 || img.width > MAX_SIDE || img.height < 1 || img.height > MAX_SIDE) throw new Error("icon size");
  if (n < 1 || n > MAX_COLORS) throw new Error("icon colours");
  const out = new Uint8Array(HEADER + 4 * n + img.width * img.height);
  const v = new DataView(out.buffer);
  out.set([0x44, 0x50, 0x49, 0x31]); // DPI1
  v.setUint16(4, img.width, true);
  v.setUint16(6, img.height, true);
  v.setUint16(8, n, true);
  v.setUint16(10, 0, true);
  img.palette.forEach(([r, g, b, a], i) => out.set([b, g, r, a], HEADER + 4 * i));
  out.set(img.pixels.subarray(0, img.width * img.height), HEADER + 4 * n);
  return out;
}

export type IconProblem = "short" | "magic" | "size" | "colors" | "reserved" | "length" | "index";

/** Decodes an icon file, or tells what is wrong with it (the same checks as the deck). */
export function decodeIcon(file: Uint8Array): IndexedImage | IconProblem {
  if (file.length < HEADER) return "short";
  if (file[0] !== 0x44 || file[1] !== 0x50 || file[2] !== 0x49 || file[3] !== 0x31) return "magic";
  const v = new DataView(file.buffer, file.byteOffset, file.length);
  const width = v.getUint16(4, true);
  const height = v.getUint16(6, true);
  const n = v.getUint16(8, true);
  if (width < 1 || width > MAX_SIDE || height < 1 || height > MAX_SIDE) return "size";
  if (n < 1 || n > MAX_COLORS) return "colors";
  if (v.getUint16(10, true) !== 0) return "reserved";
  const start = HEADER + 4 * n;
  if (file.length !== start + width * height) return "length";
  const pixels = file.slice(start);
  for (const p of pixels) if (p >= n) return "index";
  const palette: IndexedImage["palette"] = [];
  for (let i = 0; i < n; i++) {
    const o = HEADER + 4 * i;
    palette.push([file[o + 2]!, file[o + 1]!, file[o]!, file[o + 3]!]);
  }
  return { width, height, palette, pixels };
}

/** RGBA bytes of an indexed image, for a canvas. */
export function toRgba(img: IndexedImage): Uint8ClampedArray {
  const out = new Uint8ClampedArray(img.width * img.height * 4);
  img.pixels.forEach((p, i) => out.set(img.palette[p] ?? [0, 0, 0, 0], i * 4));
  return out;
}

/** "i-" + the first 10 bytes of the file's SHA-256, lower case. */
export function iconIdOf(file: Uint8Array): string {
  return "i-" + hex(sha256(file).subarray(0, 10));
}

export const UPLOADED_ICON = /^i-[0-9a-f]{20}$/;

export function toBase64(bytes: Uint8Array): string {
  let s = "";
  for (let i = 0; i < bytes.length; i += 0x8000) s += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
  return btoa(s);
}

export function fromBase64(text: string): Uint8Array {
  const s = atob(text);
  const out = new Uint8Array(s.length);
  for (let i = 0; i < s.length; i++) out[i] = s.charCodeAt(i);
  return out;
}
