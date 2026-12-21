// Built-in icons of the firmware (D-036): "sym:<name>" -> the LVGL symbol (a Font Awesome 5 glyph) it draws, with the
// glyph's advance in LVGL 9.6's Montserrat 20 / 28 / 48, the icon fonts of the small / medium / large screen class.
// Names: k_symbols in firmware/src/ui/deck_ui.c (symbols.test.ts keeps them in step); code points: lv_symbol_def.h.
import type { ScreenClass } from "../geometry/screen";

export const SYMBOLS = {
  audio: [0xf001, 20, 28, 48],
  bell: [0xf0f3, 18, 25, 42],
  bluetooth: [0xf293, 18, 25, 42],
  call: [0xf095, 20, 28, 48],
  charge: [0xf0e7, 13, 18, 30],
  close: [0xf00d, 14, 19, 33],
  copy: [0xf0c5, 18, 25, 42],
  cut: [0xf0c4, 18, 25, 42],
  directory: [0xf07b, 20, 28, 48],
  down: [0xf078, 18, 25, 42],
  download: [0xf019, 20, 28, 48],
  edit: [0xf304, 20, 28, 48],
  eject: [0xf052, 18, 25, 42],
  envelope: [0xf0e0, 20, 28, 48],
  eye_close: [0xf070, 25, 35, 60],
  eye_open: [0xf06e, 23, 32, 54],
  file: [0xf15b, 15, 21, 36],
  gps: [0xf124, 20, 28, 48],
  home: [0xf015, 23, 32, 54],
  image: [0xf03e, 20, 28, 48],
  keyboard: [0xf11c, 23, 32, 54],
  left: [0xf053, 13, 18, 30],
  list: [0xf00b, 20, 28, 48],
  loop: [0xf079, 25, 35, 60],
  minus: [0xf068, 18, 25, 42],
  mute: [0xf026, 10, 14, 24],
  next: [0xf051, 18, 25, 42],
  ok: [0xf00c, 20, 28, 48],
  paste: [0xf0ea, 18, 25, 42],
  pause: [0xf04c, 18, 25, 42],
  play: [0xf04b, 18, 25, 42],
  plus: [0xf067, 18, 25, 42],
  power: [0xf011, 20, 28, 48],
  prev: [0xf048, 18, 25, 42],
  refresh: [0xf021, 20, 28, 48],
  right: [0xf054, 13, 18, 30],
  save: [0xf0c7, 18, 25, 42],
  settings: [0xf013, 20, 28, 48],
  shuffle: [0xf074, 20, 28, 48],
  stop: [0xf04d, 18, 25, 42],
  trash: [0xf2ed, 18, 25, 42],
  up: [0xf077, 18, 25, 42],
  upload: [0xf093, 20, 28, 48],
  usb: [0xf287, 25, 35, 60],
  video: [0xf008, 20, 28, 48],
  volume_max: [0xf028, 23, 32, 54],
  volume_mid: [0xf027, 15, 21, 36],
  warning: [0xf071, 23, 32, 54],
  wifi: [0xf1eb, 25, 35, 60],
} as const satisfies Record<string, readonly [number, number, number, number]>;

export type SymbolName = keyof typeof SYMBOLS;
export const SYMBOL_NAMES = Object.keys(SYMBOLS) as SymbolName[];

/** Line height and pixel size of the symbol font by screen class (LVGL Montserrat 20 / 28 / 48). */
export const SYMBOL_FONT: Record<ScreenClass, { size: number; line: number }> = {
  small: { size: 20, line: 22 },
  medium: { size: 28, line: 30 },
  large: { size: 48, line: 52 },
};

function entry(iconId: string | undefined): readonly [number, number, number, number] | null {
  if (!iconId?.startsWith("sym:")) return null;
  return (SYMBOLS as Record<string, readonly [number, number, number, number]>)[iconId.slice(4)] ?? null;
}

/** The glyph of a "sym:" icon id, or null if the id is not a built-in symbol. */
export function symbolGlyph(iconId: string | undefined): string | null {
  const e = entry(iconId);
  return e ? String.fromCodePoint(e[0]) : null;
}

/** Width the deck gives the symbol (its advance in the icon font). */
export function symbolWidth(iconId: string | undefined, screenClass: ScreenClass): number {
  const e = entry(iconId);
  if (!e) return 0;
  return screenClass === "small" ? e[1] : screenClass === "medium" ? e[2] : e[3];
}

/** Font Awesome 5 Brands holds these two; the others are in Solid. */
export const BRAND_SYMBOLS: ReadonlySet<string> = new Set(["bluetooth", "usb"]);
