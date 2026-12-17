// Colours of the deck's UI (firmware/src/ui/deck_ui.c).
export const DECK_BG = 0x0f1318;
export const TILE_BG = 0x1c232b;
export const TILE_BORDER = 0x2b3540;
export const TEXT_LIGHT = 0xe6ebf0;
export const TEXT_DARK = 0x14181d;
export const MUTED = 0x7d8994;
export const ON_OUTLINE = 0x4c9aff;
/** Icon colours of tiles without their own background, by tile index. */
export const ACCENTS = [0x4c9aff, 0x2ec4b6, 0xffb547, 0xff6b6b, 0x9b7bff];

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

/** tile_refresh(): background, text and icon colour of the tile at `index`. */
export function tileColors(bgColor: number | undefined, index: number): TileColors {
  const ownBg = !!bgColor;
  const bg = ownBg ? bgColor! : TILE_BG;
  const text = isLight(bg) ? TEXT_DARK : TEXT_LIGHT;
  return { bg, text, accent: ownBg ? text : ACCENTS[index % ACCENTS.length]!, ownBg };
}

/** Tile colours offered in the inspector. Pure black would read as "no colour" (bg_color 0), so it is left out. */
export const SWATCHES = [0x2b5797, 0x2d8cff, 0x2ec4b6, 0x2e9d5b, 0x7cb342, 0xffb547, 0xf57c00, 0xd6453d, 0xe0457b, 0x9b7bff, 0x5c6bc0, 0x546e7a, 0xeceff1];
