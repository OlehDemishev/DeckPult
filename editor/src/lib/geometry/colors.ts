// Colours of the deck's UI (firmware/src/ui/deck_theme.c and tile_colors() of deck_ui.c). colors.test.ts compares them.
export interface Theme {
  light: boolean;
  bg: number;
  tile: number;
  tintBase: number;
  text: number;
  muted: number;
  /** Under the time or another text of a neutral tile. */
  caption: number;
  /** Pages that are not shown, in the status bar. */
  dot: number;
  /** Today in the calendar. */
  red: number;
}

export const DARK: Theme = {
  light: false, bg: 0x000000, tile: 0x1f1f22, tintBase: 0x0b0b0d, text: 0xffffff, muted: 0x8e8e93, caption: 0xff9f0a, dot: 0x5a5a5f, red: 0xff453a,
};
export const LIGHT: Theme = {
  light: true, bg: 0xefeff4, tile: 0xffffff, tintBase: 0xffffff, text: 0x000000, muted: 0x6c6c70, caption: 0xc93400, dot: 0xb4b4ba, red: 0xe0281e,
};
export const themeOf = (light: boolean | undefined): Theme => (light ? LIGHT : DARK);

/** Text on a tile filled with its colour, in both themes. */
export const TEXT_LIGHT = 0xffffff;
export const TEXT_DARK = 0x000000;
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
export function mix(a: number, b: number, percentA: number): number {
  let out = 0;
  for (const shift of [0, 8, 16])
    out |= Math.trunc((((a >> shift) & 0xff) * percentA + ((b >> shift) & 0xff) * (100 - percentA)) / 100) << shift;
  return out;
}

/**
 * tile_colors(): a tile at rest is a dark (or light) tint of its colour with the icon in the colour itself; one that is on
 * is filled with the colour. `neutral`: a widget without a colour of its own (a clock, a text).
 */
export function tileColors(bgColor: number | undefined, index: number, on = false, neutral = false, theme: Theme = DARK): TileColors {
  const ownBg = !!bgColor;
  const color = ownBg ? bgColor! : ACCENTS[index % ACCENTS.length]!;
  if (on) {
    const text = isLight(color) ? TEXT_DARK : TEXT_LIGHT;
    return { bg: color, text, accent: text, ownBg };
  }
  let accent = color;
  for (let i = 0; i < 4; i++) {
    const [r, g, b] = [(accent >> 16) & 0xff, (accent >> 8) & 0xff, accent & 0xff];
    const brightness = Math.trunc((r * 299 + g * 587 + b * 114) / 1000);
    if (theme.light ? brightness <= 150 : brightness >= 90) break;
    accent = theme.light ? mix(accent, 0x000000, 85) : mix(accent, 0xffffff, 75);
  }
  return { bg: neutral && !ownBg ? theme.tile : mix(color, theme.tintBase, 20), text: theme.text, accent, ownBg };
}

/** Tile colours offered in the inspector. Pure black would read as "no colour" (bg_color 0), so it is left out. */
export const SWATCHES = [0x2b5797, 0x2d8cff, 0x2ec4b6, 0x2e9d5b, 0x7cb342, 0xffb547, 0xf57c00, 0xd6453d, 0xe0457b, 0x9b7bff, 0x5c6bc0, 0x546e7a, 0xeceff1];
