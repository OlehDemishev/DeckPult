// Built-in icons of the firmware (D-036): "sym:<name>" -> the Phosphor Fill glyph the deck draws for it. Names: k_symbols
// in firmware/src/ui/deck_ui.c; code points: the table in firmware/scripts/gen-fonts.sh (symbols.test.ts checks both).
import type { ScreenClass } from "../geometry/screen";

export const SYMBOLS = {
  audio: 0xe340,
  bell: 0xe0ce,
  bluetooth: 0xe0da,
  call: 0xe3b8,
  camera: 0xe10e,
  charge: 0xe2de,
  close: 0xe4f6,
  copy: 0xe1ca,
  cut: 0xeae0,
  directory: 0xe24a,
  down: 0xe136,
  download: 0xe20c,
  edit: 0xe3b4,
  eject: 0xe212,
  envelope: 0xe218,
  eye_close: 0xe224,
  eye_open: 0xe220,
  file: 0xe230,
  gps: 0xeade,
  home: 0xe2c2,
  image: 0xe2ca,
  keyboard: 0xe2d8,
  left: 0xe138,
  lightbulb: 0xe2dc,
  list: 0xe2f0,
  loop: 0xe3f6,
  microphone: 0xe326,
  microphone_off: 0xe328,
  minus: 0xe32a,
  mute: 0xe45c,
  next: 0xe5a6,
  ok: 0xe182,
  paste: 0xe198,
  pause: 0xe39e,
  play: 0xe3d0,
  plus: 0xe3d4,
  power: 0xe3da,
  prev: 0xe5a4,
  refresh: 0xe036,
  right: 0xe13a,
  save: 0xe248,
  settings: 0xe270,
  shuffle: 0xe422,
  stop: 0xe46c,
  trash: 0xe4a6,
  up: 0xe13c,
  upload: 0xe4c0,
  usb: 0xe956,
  video: 0xe792,
  volume_max: 0xe44a,
  volume_mid: 0xe44c,
  warning: 0xe4e0,
  wifi: 0xe4ea,
} as const satisfies Record<string, number>;

export type SymbolName = keyof typeof SYMBOLS;
export const SYMBOL_NAMES = Object.keys(SYMBOLS) as SymbolName[];

/** Pixel size (also every glyph's advance) and line height of the symbol font by screen class: deck_icon_24 / 34 / 56. */
export const SYMBOL_FONT: Record<ScreenClass, { size: number; line: number }> = {
  small: { size: 24, line: 23 },
  medium: { size: 34, line: 33 },
  large: { size: 56, line: 53 },
};

function codePoint(iconId: string | undefined): number | null {
  if (!iconId?.startsWith("sym:")) return null;
  return (SYMBOLS as Record<string, number>)[iconId.slice(4)] ?? null;
}

/** The glyph of a "sym:" icon id, or null if the id is not a built-in symbol. */
export function symbolGlyph(iconId: string | undefined): string | null {
  const c = codePoint(iconId);
  return c === null ? null : String.fromCodePoint(c);
}

/** Width the deck gives the symbol (its advance in the icon font). */
export function symbolWidth(iconId: string | undefined, screenClass: ScreenClass): number {
  return codePoint(iconId) === null ? 0 : SYMBOL_FONT[screenClass].size;
}
