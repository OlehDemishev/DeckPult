// Encoded size of the LayoutPage envelope that carries a page (proto/deckpult.proto), to check LINK.md rule 5 before
// the app refuses the layout. Counts as a protobuf encoder does; seq, ack and revision at their largest.
import {
  MEDIA_KEYS,
  PAGE_MODES,
  SWIPE_ACTIONS,
  SWIPE_DIRECTIONS,
  TILE_KINDS,
  type HidAction,
  type Page,
  type SwipeBinding,
  type Tile,
  type ToggleOn,
  enumNumber,
} from "./types";

/** LINK.md rule 5. */
export const MAX_ENVELOPE_BYTES = 33_024;

const encoder = new TextEncoder();

export function varintSize(value: number): number {
  if (value < 0) return 10;
  let n = 1;
  let v = Math.floor(value);
  while (v >= 0x80) {
    v = Math.floor(v / 128);
    n++;
  }
  return n;
}

const tagSize = (field: number) => varintSize(field << 3);
const lenField = (field: number, length: number) => tagSize(field) + varintSize(length) + length;

function str(field: number, value: string | undefined): number {
  if (!value) return 0;
  return lenField(field, encoder.encode(value).length);
}

function uint(field: number, value: number | undefined): number {
  return value ? tagSize(field) + varintSize(value) : 0;
}

function packed(field: number, values: readonly number[] | undefined): number {
  if (!values?.length) return 0;
  return lenField(field, values.reduce((s, v) => s + varintSize(v), 0));
}

function hidAction(a: HidAction): number {
  if (a.hotkey && typeof a.hotkey === "object") {
    const body = uint(1, a.hotkey.modifiers) + packed(2, a.hotkey.keycodes);
    return body;
  }
  if (typeof a.text === "string") return lenField(2, encoder.encode(a.text).length);
  if (a.media !== undefined) return tagSize(3) + varintSize(enumNumber(a.media, MEDIA_KEYS));
  return 0;
}

function hidActionMessage(a: HidAction): number {
  // A hotkey is a nested message inside the HidAction message.
  if (a.hotkey && typeof a.hotkey === "object") return lenField(1, hidAction(a));
  return hidAction(a);
}

function actions(field: number, list: readonly HidAction[] | undefined): number {
  return (list ?? []).reduce((s, a) => s + lenField(field, hidActionMessage(a)), 0);
}

function toggleOn(on: ToggleOn): number {
  return str(1, on.label) + str(2, on.iconId) + uint(3, on.bgColor) + actions(4, on.hidActions) + packed(5, on.delaysMs);
}

function tile(t: Tile): number {
  return (
    str(1, t.keyId) +
    uint(2, t.col) +
    uint(3, t.row) +
    uint(4, t.colSpan) +
    uint(5, t.rowSpan) +
    uint(6, enumNumber(t.kind, TILE_KINDS)) +
    str(7, t.label) +
    str(8, t.iconId) +
    uint(9, t.bgColor) +
    actions(10, t.hidActions) +
    packed(11, t.delaysMs) +
    str(12, t.targetPageId) +
    (t.toggleOn ? lenField(13, toggleOn(t.toggleOn)) : 0)
  );
}

function swipe(s: SwipeBinding): number {
  return (
    uint(1, enumNumber(s.direction, SWIPE_DIRECTIONS)) +
    uint(2, enumNumber(s.action, SWIPE_ACTIONS)) +
    str(3, s.targetPageId) +
    actions(4, s.hidActions) +
    packed(5, s.delaysMs)
  );
}

export function pageSize(p: Page): number {
  return (
    str(1, p.pageId) +
    str(2, p.name) +
    uint(3, enumNumber(p.mode, PAGE_MODES)) +
    uint(4, p.cols) +
    uint(5, p.rows) +
    (p.tiles ?? []).reduce((s, t) => s + lenField(6, tile(t)), 0) +
    (p.swipes ?? []).reduce((s, sw) => s + lenField(7, swipe(sw)), 0)
  );
}

/** Size of Envelope{seq, ack, layout_page{revision, index, page}}; seq, ack and revision default to 2^32 - 1. */
export function layoutPageEnvelopeSize(p: Page, index: number, at: { seq?: number; ack?: number; revision?: number } = {}): number {
  const maxU32 = 0xffffffff;
  const layoutPage = uint(1, at.revision ?? maxU32) + uint(2, index) + lenField(3, pageSize(p));
  return uint(1, at.seq ?? maxU32) + uint(2, at.ack ?? maxU32) + lenField(35, layoutPage);
}
