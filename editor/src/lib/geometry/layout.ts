// Where the deck draws a page: a pure TypeScript port of firmware/src/ui/deck_ui.c (build_grid, build_ring,
// build_carousel, build_single, tile_create, tile_refresh and the status bar). All numbers are deck pixels.
// C integer division truncates; float maths of the ring runs in single precision as on the device.
import { type Mode, type Screen, type ScreenClass, autoMode, pageGrid } from "./screen";
import { type DeckFont, type TextFontSize, deckFont, labelLines, unwrappedWidth } from "./text";

const f32 = Math.fround;
const div = (a: number, b: number) => Math.trunc(a / b);

export interface Metrics {
  /** Line height of the symbol font (deck_icon_24 / 34 / 56). */
  iconLine: number;
  text: TextFontSize;
  title: TextFontSize;
  /** Large values made of digits (deck_num_40 / 80). */
  number: TextFontSize;
  /** Status bar symbol font: line height and advance of the USB, Bluetooth and Wi-Fi symbols (deck_icon_16 / 22). */
  status: { line: number; usb: number; bluetooth: number; wifi: number };
  pad: number;
  gap: number;
  barH: number;
}

/** metrics_for() */
export function metricsFor(screenClass: ScreenClass): Metrics {
  const status16 = { line: 16, usb: 16, bluetooth: 16, wifi: 16 };
  const status22 = { line: 21, usb: 22, bluetooth: 22, wifi: 22 };
  if (screenClass === "large") return { iconLine: 53, text: 20, title: 28, number: 80, status: status22, pad: 20, gap: 16, barH: 56 };
  if (screenClass === "medium") return { iconLine: 33, text: 13, title: 20, number: 40, status: status16, pad: 12, gap: 10, barH: 40 };
  return { iconLine: 23, text: 16, title: 16, number: 40, status: status16, pad: 8, gap: 6, barH: 32 };
}

export interface Rect {
  x: number;
  y: number;
  w: number;
  h: number;
}

export interface TileBox extends Rect {
  /** Index of the tile in page.tiles (also picks its accent colour). */
  index: number;
  circle: boolean;
  /** Grid only: the cells it takes on the deck (a tile that does not fit is shown 1x1). */
  colSpan: number;
  rowSpan: number;
  shrunk: boolean;
}

export interface GridGeometry {
  cols: number;
  rows: number;
  size: number;
  gap: number;
  x0: number;
  y0: number;
}

export interface StatusBar {
  rect: Rect;
  title: Rect;
  icons: Rect;
}

export interface RingGeometry {
  cx: number;
  cy: number;
  size: number;
  ringR: number;
  perRing: number;
  rings: number;
  ringPage: number;
  inner: number;
  centre: Rect;
  /** Width of the page name in the centre. */
  nameWidth: number;
}

export interface CarouselGeometry {
  top: number;
  height: number;
  cardW: number;
  cardH: number;
  gap: number;
  padX: number;
}

export interface PageGeometry {
  mode: Mode;
  metrics: Metrics;
  tiles: TileBox[];
  /** Indexes of tiles the deck does not show (outside the grid, or not the single widget). */
  hidden: number[];
  grid?: GridGeometry;
  statusBar?: StatusBar;
  ring?: RingGeometry;
  carousel?: CarouselGeometry;
}

export interface TilePlace {
  col: number;
  row: number;
  colSpan: number;
  rowSpan: number;
}

export interface PageShape {
  mode: Mode | null; // null = automatic
  cols: number;
  rows: number;
  tiles: readonly TilePlace[];
}

export type Link = "usb" | "bluetooth" | "wifi";

const MAX_TILES = 64;

/** Width of the status icons (link_ui_status_icons): a row of the visible symbols with half a line between them. */
export function statusIconsWidth(m: Metrics, links: readonly Link[]): number {
  if (!links.length) return 0;
  return links.reduce((s, l) => s + m.status[l], 0) + (links.length - 1) * div(m.status.line, 2);
}

/** Lays out a page as the deck would. `links` are the status symbols that take room next to the page name. */
export function layoutPage(screen: Screen, page: PageShape, opts: { ringPage?: number; links?: readonly Link[] } = {}): PageGeometry {
  const m = metricsFor(screen.screenClass);
  const mode = page.mode ?? autoMode(screen);
  const links = opts.links ?? [];
  const count = Math.min(page.tiles.length, MAX_TILES);
  const base: PageGeometry = { mode, metrics: m, tiles: [], hidden: [] };
  for (let i = count; i < page.tiles.length; i++) base.hidden.push(i);

  const statusBar = (inset: number): StatusBar => {
    const iconsW = statusIconsWidth(m, links);
    const iconsH = links.length ? m.status.line : 0;
    const titleH = deckFont(m.title).lineHeight;
    return {
      rect: { x: 0, y: 0, w: screen.width, h: m.barH },
      title: { x: inset, y: div(m.barH, 2) - div(titleH, 2), w: screen.width - 2 * inset - iconsW - m.gap, h: titleH },
      icons: { x: screen.width - inset - iconsW, y: div(m.barH, 2) - div(iconsH, 2), w: iconsW, h: iconsH },
    };
  };

  if (mode === "ring") {
    const d = Math.min(screen.width, screen.height);
    const cx = div(screen.width, 2);
    const cy = div(screen.height, 2);
    const size = div(d * 11, 60);
    const ringR = div(d, 2) - m.pad - div(size, 2);
    const fit = Math.trunc(f32(f32(f32(6.2831853) * ringR) / f32(size * f32(1.2))));
    const perRing = Math.min(12, Math.max(1, fit));
    const rings = count ? Math.ceil(count / perRing) : 1;
    const ringPage = (opts.ringPage ?? 0) % rings;
    const first = ringPage * perRing;
    const n = Math.min(perRing, count - first);
    for (let k = 0; k < n; k++) {
      const a = f32(f32(f32(k * f32(6.2831853)) / n) - f32(1.5707963));
      const x = cx + lroundf(f32(ringR * f32(Math.cos(a)))) - div(size, 2);
      const y = cy + lroundf(f32(ringR * f32(Math.sin(a)))) - div(size, 2);
      base.tiles.push({ index: first + k, x, y, w: size, h: size, circle: true, colSpan: 1, rowSpan: 1, shrunk: false });
    }
    for (let i = 0; i < count; i++) if (i < first || i >= first + n) base.hidden.push(i);
    base.hidden.sort((a, b) => a - b);
    const inner = 2 * (ringR - div(size, 2) - m.gap);
    const centre = { x: div(screen.width - inner, 2), y: div(screen.height - inner, 2), w: inner, h: inner };
    base.ring = { cx, cy, size, ringR, perRing, rings, ringPage, inner, centre, nameWidth: div(inner * 8, 10) };
    return base;
  }

  if (mode === "carousel") {
    const top = screen.round ? 0 : m.barH;
    if (!screen.round) base.statusBar = statusBar(m.pad);
    const h = screen.height - top - m.pad;
    let cardH = screen.round ? div(h * 6, 10) : h;
    const cardW = Math.min(div(screen.width * 7, 10), div(cardH * 3, 2));
    cardH = Math.min(cardH, div(cardW * 5, 4));
    const padX = div(screen.width - cardW, 2);
    base.carousel = { top, height: h, cardW, cardH, gap: m.gap, padX };
    const y = top + div(h - cardH, 2);
    for (let i = 0; i < count; i++)
      base.tiles.push({ index: i, x: padX + i * (cardW + m.gap), y, w: cardW, h: cardH, circle: false, colSpan: 1, rowSpan: 1, shrunk: false });
    return base;
  }

  if (mode === "single") {
    for (let i = 1; i < count; i++) base.hidden.push(i);
    if (screen.round) {
      const d = Math.min(screen.width, screen.height) - 2 * m.pad;
      if (count) base.tiles.push({ index: 0, x: div(screen.width - d, 2), y: div(screen.height - d, 2), w: d, h: d, circle: true, colSpan: 1, rowSpan: 1, shrunk: false });
    } else {
      base.statusBar = statusBar(m.pad);
      if (count)
        base.tiles.push({ index: 0, x: m.pad, y: m.barH, w: screen.width - 2 * m.pad, h: screen.height - m.barH - m.pad, circle: false, colSpan: 1, rowSpan: 1, shrunk: false });
    }
    return base;
  }

  // Grid. Round screens: the grid sits in the inscribed square, without a status bar.
  const { cols, rows } = pageGrid(screen, page.cols, page.rows);
  const d = Math.min(screen.width, screen.height);
  const top = screen.round ? div(screen.height - div(d * 7, 10), 2) : m.barH;
  const areaW = screen.round ? div(d * 7, 10) : screen.width - 2 * m.pad;
  const areaH = screen.round ? div(d * 7, 10) : screen.height - m.barH - m.pad;
  const gap = m.gap;
  const size = Math.min(div(areaW - (cols - 1) * gap, cols), div(areaH - (rows - 1) * gap, rows));
  const gridW = cols * size + (cols - 1) * gap;
  const gridH = rows * size + (rows - 1) * gap;
  const x0 = div(screen.width - gridW, 2);
  const y0 = top + div(areaH - gridH, 2);
  if (!screen.round) base.statusBar = statusBar(x0);
  base.grid = { cols, rows, size, gap, x0, y0 };
  for (let i = 0; i < count; i++) {
    const t = page.tiles[i]!;
    if (t.col >= cols || t.row >= rows) {
      base.hidden.push(i);
      continue;
    }
    let cs = t.colSpan >= 2 ? 2 : 1;
    let rs = t.rowSpan >= 2 ? 2 : 1;
    let shrunk = false;
    if (t.col + cs > cols) (cs = 1), (shrunk = true);
    if (t.row + rs > rows) (rs = 1), (shrunk = true);
    base.tiles.push({
      index: i,
      x: x0 + t.col * (size + gap),
      y: y0 + t.row * (size + gap),
      w: cs * size + (cs - 1) * gap,
      h: rs * size + (rs - 1) * gap,
      circle: false,
      colSpan: cs,
      rowSpan: rs,
      shrunk,
    });
  }
  base.hidden.sort((a, b) => a - b);
  return base;
}

/** lroundf: rounds half away from zero. */
function lroundf(v: number): number {
  return v < 0 ? -Math.round(-v) : Math.round(v);
}

/** status_bar_in(): one dot per page in the middle of the bar, none where the page name needs the room. */
export function pageDots(screen: Screen, name: string, bar: StatusBar, page: number, count: number): Array<Rect & { current: boolean }> {
  const m = metricsFor(screen.screenClass);
  const dot = Math.max(4, div(m.barH, 7));
  const step = div(dot * 9, 5);
  const wide = div(dot * 5, 2);
  let x = div(screen.width - ((count - 1) * step + wide), 2);
  if (count < 2 || page < 0 || page >= count || bar.title.x + unwrappedWidth(name, deckFont(m.title)) + m.gap > x) return [];
  return Array.from({ length: count }, (_, i) => {
    const current = i === page;
    const r = { x, y: div(m.barH, 2) - div(dot, 2), w: current ? wide : dot, h: dot, current };
    x += current ? step + div(dot * 3, 2) : step;
    return r;
  });
}

// ---- Tile contents ------------------------------------------------------------------------------------------------

export interface TileView {
  label: string;
  /**
   * Size of the icon: a symbol's advance x the symbol font's line height, or an uploaded picture's own size
   * (`picture`: scaled down here to the room the tile has, never up); null = none.
   */
  icon: { w: number; h: number; picture?: boolean } | null;
  valueText?: string;
  progress?: boolean;
  /** A dial: its bar is what the finger moves. */
  dial?: boolean;
}

export interface TileContent {
  pad: number;
  radius: number;
  showIcon: boolean;
  showValue: boolean;
  showLabel: boolean;
  /** Relative to the tile's top left corner. */
  icon: Rect | null;
  value: Rect | null;
  label: Rect | null;
  labelLines: string[];
  /** The bar of a level, along the bottom. */
  bar: Rect | null;
  font: DeckFont;
  valueFont: DeckFont;
}

/** icon_image(): the size of a picture in at most maxW x maxH. */
function pictureSize(w: number, h: number, maxW: number, maxH: number): { w: number; h: number } | null {
  if (maxW < 1 || maxH < 1) return null;
  if (w <= maxW && h <= maxH) return { w, h };
  return maxW * h <= maxH * w ? { w: maxW, h: Math.max(1, div(h * maxW, w)) } : { w: Math.max(1, div(w * maxH, h)), h: maxH };
}

/** value_font(): big digits if the value has nothing else and they fit, else the title font. */
function valueFont(m: Metrics, value: string, w: number, h: number): DeckFont {
  const digits = deckFont(m.number);
  return /^[ %+-:°]*$/.test(value) && digits.textWidth(value) <= w && digits.lineHeight <= h ? digits : deckFont(m.title);
}

export interface RingContent {
  ring: Rect;
  stroke: number;
  value: Rect & { text: string; font: DeckFont };
  label: Rect | null;
  labelLine: string;
}

/** tile_ring(): the level as a ring around its number, the label below; null if there is no room (then: the bar). */
export function ringContent(screen: Screen, box: Rect & { circle: boolean }, valueText: string, label: string): RingContent | null {
  const m = metricsFor(screen.screenClass);
  const small = deckFont(m.text);
  const pad = div(Math.min(box.w, box.h), 12);
  const lineH = label ? small.lineHeight : 0;
  const d = Math.min(box.w - 2 * pad, box.h - 2 * pad - lineH);
  if (box.circle || d < 2 * small.lineHeight) return null;
  const stroke = Math.max(4, Math.min(24, div(d, 8)));
  const text = valueText.replace(/%$/, "");
  const inner = d - 2 * stroke - 4;
  const font = [valueFont(m, text, div(inner * 3, 4), inner), deckFont(m.title), small].find((f) => f.textWidth(text) <= inner && f.lineHeight <= inner);
  if (!font || new TextEncoder().encode(text).length > 11) return null;
  const top = div(box.h - d - lineH, 2);
  const padX = div(Math.min(box.w, box.h), 20);
  const cw = box.w - 2 * padX;
  return {
    ring: { x: div(box.w - d, 2), y: top, w: d, h: d },
    stroke,
    value: { x: 0, y: top + div(d - font.lineHeight, 2), w: box.w, h: font.lineHeight, text, font },
    label: label ? { x: padX, y: top + d, w: cw, h: lineH } : null,
    labelLine: label ? (labelLines(label, small, cw, lineH)[0] ?? "") : "",
  };
}

/** The number on a ring button: its rim says that it is a percentage. */
export function ringButtonValue(screen: Screen, width: number, value: string, progress: boolean): { text: string; font: DeckFont } {
  const text = progress && value.length > 1 && value.endsWith("%") ? value.slice(0, -1) : value;
  const title = deckFont(metricsFor(screen.screenClass).title);
  return { text, font: title.textWidth(text) <= div(width * 7, 10) ? title : deckFont(13) };
}

/** TILE_RADIUS() */
export function tileRadius(screen: Screen, side: number): number {
  return Math.min(div(side * 27, 100), div(Math.min(screen.width, screen.height), 12));
}

/** tile_create() + tile_refresh(): what a tile shows and where (relative to the tile). */
export function tileContent(screen: Screen, box: Rect & { circle: boolean }, view: TileView): TileContent {
  const m = metricsFor(screen.screenClass);
  const font = deckFont(m.text);
  let numbers = deckFont(m.title);
  const side = Math.min(box.w, box.h);
  const pad = box.circle ? div(side * 3, 20) : div(side, 12);
  const gap = div(pad, 2);
  const padX = box.circle ? pad : div(side, 20);
  const radius = box.circle ? div(side, 2) : tileRadius(screen, side);
  const hasValue = !!view.valueText;
  const hasLabel = view.label.length > 0;
  const hasIcon = !!view.icon;
  const picture = view.icon?.picture ? view.icon : null;
  let icon: { w: number; h: number } | null = view.icon;
  const lineH = font.lineHeight;
  let showIcon: boolean;
  let showValue: boolean;
  let showLabel: boolean;
  let lines = 1;
  const barH = view.dial ? Math.max(8, div(side, 6)) : Math.max(4, div(side, 24));
  const barRoom = view.progress && !box.circle ? barH + gap : 0;
  if (box.circle && box.w < div(screen.width, 2)) {
    // A ring button has room for one thing: value, else icon, else the label.
    showValue = hasValue;
    numbers = ringButtonValue(screen, box.w, view.valueText ?? "", !!view.progress).font;
    showIcon = !hasValue && hasIcon;
    showLabel = !hasValue && !hasIcon && hasLabel;
    if (picture) icon = pictureSize(picture.w, picture.h, div(box.w * 7, 10), div(box.w * 7, 10));
  } else {
    // What fits, in this order of priority: value, label, icon; then a second label line if there is room.
    let room = box.circle ? div(box.h * 7, 10) : box.h - 2 * pad;
    const textW = box.circle ? div(box.w * 7, 10) : box.w - 2 * padX;
    room -= barRoom;
    numbers = valueFont(m, view.valueText ?? "", textW, room - (hasLabel ? lineH + gap : 0) - (hasIcon ? (icon?.h ?? 0) + gap : 0));
    const valueH = numbers.lineHeight + gap;
    showValue = hasValue && valueH - gap <= room;
    if (showValue) room -= valueH;
    showLabel = hasLabel && lineH <= room;
    if (showLabel) room -= lineH + gap;
    // A picture needs the room a symbol needs, unless it is smaller itself; it then grows up to its size.
    const need = picture ? Math.min(m.iconLine, picture.h) : (icon?.h ?? 0);
    showIcon = hasIcon && need <= room;
    if (showIcon) {
      const iconRoom = picture ? Math.min(room, picture.h) : need;
      if (picture) icon = pictureSize(picture.w, picture.h, textW, iconRoom);
      room -= iconRoom + gap;
    }
    if (showLabel && unwrappedWidth(view.label, font) > textW && room >= lineH) lines = 2;
  }
  // Flex column, centred, inside the content box.
  const cw = box.w - 2 * padX;
  const ch = box.h - 2 * pad - barRoom;
  const parts: Array<["icon" | "value" | "label", number, number]> = [];
  if (showIcon && icon) parts.push(["icon", icon.w, icon.h]);
  if (showValue) parts.push(["value", cw, numbers.lineHeight]);
  if (showLabel) parts.push(["label", cw, lines * lineH]);
  const total = parts.reduce((s, [, , h]) => s + h, 0) + Math.max(0, parts.length - 1) * gap;
  let y = pad + div(ch - total, 2);
  // lv_flex.c: the track is as wide as its widest item and centred; items are centred in it, its width rounded up to even.
  const trackW = Math.max(0, ...parts.map(([, w]) => w));
  const trackX = padX + div(cw - trackW, 2);
  const at: Record<string, Rect | null> = { icon: null, value: null, label: null };
  for (const [part, w, h] of parts) {
    at[part] = { x: trackX + div(((trackW + 1) & ~1) - w, 2), y, w, h };
    y += h + gap;
  }
  return {
    pad,
    radius,
    showIcon,
    showValue,
    showLabel,
    icon: at.icon ?? null,
    value: at.value ?? null,
    label: at.label ?? null,
    labelLines: showLabel ? labelLines(view.label, font, cw, lines * lineH) : [],
    bar: barRoom ? { x: Math.max(div(side, 9), div(barH, 2)), y: box.h - pad - barH, w: box.w - 2 * Math.max(div(side, 9), div(barH, 2)), h: barH } : null,
    font,
    valueFont: numbers,
  };
}

/** A one-line title cut with dots (status bar page name, ring centre). */
export function titleLine(screen: Screen, text: string, width: number): string {
  const font = deckFont(metricsFor(screen.screenClass).title);
  return labelLines(text, font, width, font.lineHeight)[0] ?? "";
}
