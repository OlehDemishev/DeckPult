// LVGL 9 text measuring and label wrapping, ported from lv_text.c and lv_label.c (LV_LABEL_LONG_MODE_DOTS) so that
// the preview cuts a label at the same character as the deck. Widths come from the deck's own fonts
// (font-metrics.json, written by scripts/gen-font-metrics.mjs from firmware/src/ui/fonts).
import metrics from "./font-metrics.json";

export type TextFontSize = 13 | 16 | 20 | 28 | 40 | 80;

interface FontData {
  lineHeight: number;
  kernScale: number;
  rightClasses: number;
  kern: number[];
  glyphs: Record<string, [number, number, number]>;
}

const FONTS = metrics as unknown as Record<string, FontData>;

/** LV_TXT_BREAK_CHARS of firmware/include/lv_conf.h. */
const BREAK_CHARS = " ,.;:-_)]}/";
const DOT_NUM = 3;

export class DeckFont {
  readonly lineHeight: number;
  private readonly data: FontData;

  constructor(readonly size: TextFontSize) {
    const data = FONTS[String(size)];
    if (!data) throw new Error(`no metrics for font ${size}`);
    this.data = data;
    this.lineHeight = data.lineHeight;
  }

  /** lv_font_get_glyph_width: advance of `letter` in whole pixels, kerned against `next` (0 = none). */
  glyphWidth(letter: number, next: number): number {
    if (isMarker(letter)) return 0;
    const isTab = letter === 9;
    const g = this.data.glyphs[String(isTab ? 32 : letter)];
    if (!g) return Math.floor(this.lineHeight / 2) + 2; // LV_USE_FONT_PLACEHOLDER
    let kern = 0;
    const n = next ? this.data.glyphs[String(next)] : undefined;
    if (n && g[1] > 0 && n[2] > 0) kern = this.data.kern[(g[1] - 1) * this.data.rightClasses + (n[2] - 1)] ?? 0;
    const kv = (kern * this.data.kernScale) >> 4;
    const adv = Math.max(0, (isTab ? g[0] * 2 : g[0]) + kv);
    return (adv + 8) >> 4;
  }

  /** lv_text_get_width over code points [from, to) of `cps`, kerning the last one against the code point after it. */
  width(cps: readonly number[], from = 0, to = cps.length): number {
    let w = 0;
    for (let i = from; i < to; i++) {
      const cw = this.glyphWidth(cps[i] ?? 0, cps[i + 1] ?? 0);
      if (cw > 0) w += cw;
    }
    return w;
  }

  /** Width of a string on one line (no wrapping). */
  textWidth(text: string): number {
    const cps = codePoints(text);
    return this.width(cps);
  }
}

const fontCache = new Map<TextFontSize, DeckFont>();
export function deckFont(size: TextFontSize): DeckFont {
  let f = fontCache.get(size);
  if (!f) fontCache.set(size, (f = new DeckFont(size)));
  return f;
}

export function codePoints(text: string): number[] {
  return Array.from(text, (c) => c.codePointAt(0) ?? 0);
}

function isMarker(c: number): boolean {
  return (
    c < 0x20 ||
    c === 0x061c ||
    c === 0x115f ||
    c === 0x1160 ||
    (c >= 0x180b && c <= 0x180e) ||
    (c >= 0x200b && c <= 0x200f) ||
    (c >= 0x2028 && c <= 0x202f) ||
    (c >= 0x205f && c <= 0x206f) ||
    c === 0xfeff ||
    c === 0xf8ff
  );
}

const isBreak = (c: number) => c === 10 || c === 13 || BREAK_CHARS.includes(String.fromCodePoint(c));
const isHangingSpace = (c: number) => c === 32 || c === 10 || c === 13;
const NO_BREAK = -1;

/** lv_text_get_next_word (LV_TXT_LINE_BREAK_LONG_LEN 0, no recolour). Returns [advance, word width]. */
function nextWord(cps: readonly number[], start: number, font: DeckFont, maxWidth: number, breakAll: boolean): [number, number] {
  if (start >= cps.length) return [0, 0];
  let i = 0;
  let curW = 0;
  let wordLen = 0;
  let breakIndex = NO_BREAK;
  let wordW = 0;
  let letter = cps[start] ?? 0;
  let letterNext = 0;
  while (start + i < cps.length) {
    letterNext = cps[start + i + 1] ?? 0;
    wordLen++;
    const lw = font.glyphWidth(letter, letterNext);
    curW += lw;
    const brk = isBreak(letter);
    if (!isHangingSpace(letter) && breakIndex === NO_BREAK && curW > maxWidth) {
      breakIndex = i;
      if (breakAll) break;
    }
    if (brk) {
      if (i === 0 && breakIndex === NO_BREAK) wordW = curW;
      wordLen--;
      break;
    }
    if (breakIndex === NO_BREAK) wordW = curW;
    i++;
    letter = letterNext;
  }
  if (breakIndex === NO_BREAK) {
    if (wordLen === 0 || (letter === 13 && letterNext === 10)) i++;
    return [i, wordW];
  }
  if (breakAll) return [breakIndex, wordW];
  return [0, 0];
}

/** lv_text_get_next_line: number of code points that form the line starting at `start`. */
export function nextLine(cps: readonly number[], start: number, font: DeckFont, maxWidth: number, breakAll = false): number {
  if (start >= cps.length) return 0;
  let i = 0;
  let max = maxWidth;
  let hanging = 0;
  let explicitNewLine = false;
  while (start + i < cps.length && max > hanging) {
    const [advance, wordW] = nextWord(cps, start + i, font, max - hanging, breakAll || i === 0);
    if (advance === 0) break;
    let spaces = true;
    for (let k = 0; k < advance; k++) if (cps[start + i + k] !== 32) spaces = false;
    if (spaces) hanging += wordW;
    else {
      max -= wordW + hanging;
      hanging = 0;
    }
    i += advance;
    const first = cps[start];
    if (first === 10 || first === 13) {
      explicitNewLine = true;
      break;
    }
    const c = cps[start + i];
    if (c === 10 || c === 13) {
      i++;
      explicitNewLine = true;
      break;
    }
  }
  if (i === 0) i = 1;
  if (!explicitNewLine) while (start + i < cps.length && cps[start + i] === 32) i++;
  return i;
}

/** lv_text_get_line_width: width without trailing spaces and line breaks. */
function lineWidth(cps: readonly number[], from: number, to: number, font: DeckFont): number {
  let end = to;
  while (end > from && isHangingSpace(cps[end - 1] ?? 0)) end--;
  return font.width(cps, from, end);
}

/** Splits text into lines as an LVGL label of `width` does; `lastBreakAll` from this line index on (dots mode). */
function wrap(cps: readonly number[], font: DeckFont, width: number, breakAllFrom = Infinity): Array<[number, number]> {
  const lines: Array<[number, number]> = [];
  let start = 0;
  while (start < cps.length) {
    const n = nextLine(cps, start, font, width, lines.length >= breakAllFrom);
    lines.push([start, start + n]);
    start += n;
  }
  return lines;
}

/** lv_text_get_size with LV_COORD_MAX width: width of the longest line (explicit line breaks only). */
export function unwrappedWidth(text: string, font: DeckFont): number {
  const cps = codePoints(text);
  return Math.max(0, ...wrap(cps, font, 0x1fffffff).map(([a, b]) => lineWidth(cps, a, b, font)));
}

/** Lines a label shows (centre aligned, LV_LABEL_LONG_MODE_DOTS) in a box of width x height, as the deck draws them. */
export function labelLines(text: string, font: DeckFont, width: number, height: number): string[] {
  const lh = font.lineHeight;
  let cps = codePoints(text);
  // Line i is the last visible one when one more line would not fit (lv_label_get_letter_on).
  const lastVisible = Math.max(0, Math.floor((height - lh) / lh));
  const all = wrap(cps, font, width);
  const textHeight = Math.max(lh, all.length * lh);
  const bytes = utf8Length(text);
  if (textHeight > height && textHeight > lh && cps.length > DOT_NUM) {
    const px = width - font.glyphWidth(46, 46) * DOT_NUM;
    let py = height;
    const over = py % lh;
    py = over >= lh ? py - over + lh : py - over;
    // Find the line at py, with break-all on the last visible line.
    const lines = wrap(cps, font, width, lastVisible);
    let y = 0;
    let li = 0;
    for (; li < lines.length - 1; li++) {
      if (py <= y + lh) break;
      y += lh;
    }
    const [ls, le0] = lines[li] ?? [0, 0];
    const le = le0 >= cps.length ? cps.length + 1 : le0; // the null terminator belongs to the last line
    let x = Math.trunc(width / 2) - Math.trunc(lineWidth(cps, ls, Math.min(le, cps.length), font) / 2);
    let i = ls;
    let iAct = ls;
    while (i < le) {
      if (i >= cps.length) {
        i = iAct;
        break;
      }
      const gw = font.glyphWidth(cps[i] ?? 0, cps[i + 1] ?? 0);
      i++;
      if (px < x + gw || i === le || i >= cps.length + 1 || iAct >= cps.length) {
        i = iAct;
        break;
      }
      x += gw;
      iAct = i;
    }
    let letterId = i;
    // Keep room for the dots (byte-wise, as lv_label_set_dots overwrites bytes).
    let byteId = utf8Length(String.fromCodePoint(...cps.slice(0, letterId)));
    while (byteId + DOT_NUM > bytes && letterId > 0) {
      letterId--;
      byteId = utf8Length(String.fromCodePoint(...cps.slice(0, letterId)));
    }
    cps = [...cps.slice(0, letterId), 46, 46, 46];
  }
  const shown = wrap(cps, font, width, lastVisible);
  const visible = Math.max(1, Math.floor(height / lh));
  return shown.slice(0, visible).map(([a, b]) => {
    let end = b;
    while (end > a && isHangingSpace(cps[end - 1] ?? 0)) end--;
    return String.fromCodePoint(...cps.slice(a, end));
  });
}

export function utf8Length(text: string): number {
  return new TextEncoder().encode(text).length;
}
