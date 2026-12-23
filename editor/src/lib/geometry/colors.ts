// Colours of the deck's UI (firmware/src/ui/deck_ui.c).
export const DECK_BG = 0x000000;
export const TILE_BG = 0x1f1f22;
const TINT_BASE = 0x0b0b0d;
export const TEXT_LIGHT = 0xffffff;
export const TEXT_DARK = 0x000000;
export const MUTED = 0x8e8e93;
/** Icon colours of tiles without their own background, by tile index. */
export const ACCENTS = [0x0a84ff, 0x40c8e0, 0xff9f0a, 0xff375f, 0xbf5af2];

/** Text that stays readable on any tile colour (perceived brightness, ITU-R BT.601 weights). */
export function isLight(rgb: number): boolean {
  const r = (rgb >> 16) & 0xff;
  const g = (rgb >> 8) & 0xff;
  const b = rgb & 0xff;
  return r * 299 + g * 587 + b * 114 > 150 * 1000;
}

export function css(rgb: number): string {
  return "#" + (rgb & 0xffffff).toString(16).padStart(6, "0");
}

export function parseHex(text: string): number | null {
  const m = /^#?([0-9a-f]{6})$/i.exec(text.trim());
  return m ? Number.parseInt(m[1]!, 16) : null;
}

export interface TileColors {
  bg: number;
  text: number;
  accent: number;
  ownBg: boolean;
}

/** mix() of deck_ui.c: `percentA` of a, the rest of b, per channel. */
function mix(a: number, b: number, percentA: number): number {
  let out = 0;
  for (const shift of [0, 8, 16])
    out |= Math.trunc((((a >> shift) & 0xff) * percentA + ((b >> shift) & 0xff) * (100 - percentA)) / 100) << shift;
  return out;
}

/**
 * tile_colors(): a tile at rest is a dark tint of its colour with the icon in the colour itself; one that is on is
 * filled with the colour. `neutral`: a widget without a colour of its own (a clock, a text).
 */
export function tileColors(bgColor: number | undefined, index: number, on = false, neutral = false): TileColors {
  const ownBg = !!bgColor;
  const color = ownBg ? bgColor! : ACCENTS[index % ACCENTS.length]!;
  if (on) {
    const text = isLight(color) ? TEXT_DARK : TEXT_LIGHT;
    return { bg: color, text, accent: text, ownBg };
  }
  let accent = color;
  for (let i = 0; i < 4; i++) {
    const [r, g, b] = [(accent >> 16) & 0xff, (accent >> 8) & 0xff, accent & 0xff];
    if (r * 299 + g * 587 + b * 114 >= 90 * 1000) break;
    accent = mix(accent, 0xffffff, 75);
  }
  return { bg: neutral && !ownBg ? TILE_BG : mix(color, TINT_BASE, 20), text: TEXT_LIGHT, accent, ownBg };
}

/** Tile colours offered in the inspector. Pure black would read as "no colour" (bg_color 0), so it is left out. */
export const SWATCHES = [0x2b5797, 0x2d8cff, 0x2ec4b6, 0x2e9d5b, 0x7cb342, 0xffb547, 0xf57c00, 0xd6453d, 0xe0457b, 0x9b7bff, 0x5c6bc0, 0x546e7a, 0xeceff1];
