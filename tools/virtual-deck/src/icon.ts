// Icon files and their ids (docs/EDITOR.md, "Icons"). Browser-safe.
import { sha256 } from "@noble/hashes/sha2.js";

export const ICON_CHUNK_BYTES = 4096;
const HEADER_BYTES = 12;
const MAX_SIDE = 128;
const MAX_COLORS = 256;
export const MAX_ICON_BYTES = HEADER_BYTES + 4 * MAX_COLORS + MAX_SIDE * MAX_SIDE;

/** True for the id of an uploaded icon ("i-" + 20 hex digits); built-in icons are "sym:...". */
export function isUploadedIconId(id: string): boolean {
  return /^i-[0-9a-f]{20}$/.test(id);
}

export function iconIdOf(file: Uint8Array): string {
  return "i-" + [...sha256(file).subarray(0, 10)].map((b) => b.toString(16).padStart(2, "0")).join("");
}

/** What is wrong with an icon file received under `id`, or undefined if it is fine. */
export function checkIcon(id: string, file: Uint8Array): string | undefined {
  if (file.length < HEADER_BYTES) return "shorter than its header";
  const view = new DataView(file.buffer, file.byteOffset, file.length);
  if (new TextDecoder("latin1").decode(file.subarray(0, 4)) !== "DPI1") return "not an icon file";
  const [width, height, colors, reserved] = [4, 6, 8, 10].map((at) => view.getUint16(at, true)) as [number, number, number, number];
  if (width < 1 || width > MAX_SIDE || height < 1 || height > MAX_SIDE) return `size ${width}x${height}`;
  if (colors < 1 || colors > MAX_COLORS) return `${colors} colours`;
  if (reserved !== 0) return "reserved field is not 0";
  const pixels = HEADER_BYTES + 4 * colors;
  if (file.length !== pixels + width * height) return `wrong length ${file.length}`;
  for (let i = pixels; i < file.length; i++) if (file[i]! >= colors) return "pixel outside the palette";
  if (iconIdOf(file) !== id) return "content does not fit the id";
  return undefined;
}
