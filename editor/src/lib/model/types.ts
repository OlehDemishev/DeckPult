// The layout document (docs/EDITOR.md, "Layout document"). Pages are deckpult.v0.Page in canonical proto3 JSON:
// lowerCamelCase names, enums as names, default values left out. Fields the editor does not know are kept as they are
// (index signatures), so a document from a newer app survives an edit.

export interface Hotkey {
  modifiers?: number;
  keycodes?: number[];
  [key: string]: unknown;
}

export interface HidAction {
  hotkey?: Hotkey;
  text?: string;
  media?: string | number;
  [key: string]: unknown;
}

export interface ToggleOn {
  label?: string;
  iconId?: string;
  bgColor?: number;
  hidActions?: HidAction[];
  delaysMs?: number[];
  [key: string]: unknown;
}

export interface Tile {
  keyId?: string;
  col?: number;
  row?: number;
  colSpan?: number;
  rowSpan?: number;
  kind?: string | number;
  label?: string;
  iconId?: string;
  bgColor?: number;
  hidActions?: HidAction[];
  delaysMs?: number[];
  targetPageId?: string;
  toggleOn?: ToggleOn;
  [key: string]: unknown;
}

export interface SwipeBinding {
  direction?: string | number;
  action?: string | number;
  targetPageId?: string;
  hidActions?: HidAction[];
  delaysMs?: number[];
  [key: string]: unknown;
}

export interface Page {
  pageId?: string;
  name?: string;
  mode?: string | number;
  cols?: number;
  rows?: number;
  tiles?: Tile[];
  swipes?: SwipeBinding[];
  [key: string]: unknown;
}

export interface LayoutDoc {
  format: number;
  layoutId?: string;
  revision?: number;
  startPageId?: string;
  rotation?: number;
  wallpaper?: string;
  transition?: string | number;
  pages: Page[];
  [key: string]: unknown;
}

export const FORMAT = 1;

export const TILE_KINDS = [
  "TILE_KIND_UNSPECIFIED",
  "TILE_KIND_HID",
  "TILE_KIND_HOST",
  "TILE_KIND_FOLDER",
  "TILE_KIND_TOGGLE",
  "TILE_KIND_WIDGET",
  "TILE_KIND_ENCODER",
] as const;
export const PAGE_MODES = [
  "PAGE_MODE_UNSPECIFIED",
  "PAGE_MODE_GRID",
  "PAGE_MODE_RING",
  "PAGE_MODE_CAROUSEL",
  "PAGE_MODE_SINGLE_WIDGET",
] as const;
export const MEDIA_KEYS = [
  "MEDIA_KEY_UNSPECIFIED",
  "MEDIA_KEY_PLAY_PAUSE",
  "MEDIA_KEY_NEXT",
  "MEDIA_KEY_PREV",
  "MEDIA_KEY_VOLUME_UP",
  "MEDIA_KEY_VOLUME_DOWN",
  "MEDIA_KEY_MUTE",
] as const;

export const SWIPE_DIRECTIONS = [
  "SWIPE_DIRECTION_UNSPECIFIED",
  "SWIPE_DIRECTION_LEFT",
  "SWIPE_DIRECTION_RIGHT",
  "SWIPE_DIRECTION_UP",
  "SWIPE_DIRECTION_DOWN",
] as const;
export const SWIPE_ACTIONS = [
  "SWIPE_ACTION_UNSPECIFIED",
  "SWIPE_ACTION_NONE",
  "SWIPE_ACTION_NEXT_PAGE",
  "SWIPE_ACTION_PREV_PAGE",
  "SWIPE_ACTION_BACK",
  "SWIPE_ACTION_OPEN_PAGE",
  "SWIPE_ACTION_HID",
] as const;

export type SwipeDirName = "left" | "right" | "up" | "down";
export type SwipeActionName = "default" | "none" | "next_page" | "prev_page" | "back" | "open_page" | "hid";

export const SWIPE_DIR = { none: 0, left: 1, right: 2, up: 3, down: 4 } as const;
export const SWIPE_ACT = { default: 0, none: 1, next_page: 2, prev_page: 3, back: 4, open_page: 5, hid: 6 } as const;

export const PAGE_TRANSITIONS = [
  "PAGE_TRANSITION_UNSPECIFIED",
  "PAGE_TRANSITION_SLIDE",
  "PAGE_TRANSITION_FADE",
  "PAGE_TRANSITION_ZOOM",
  "PAGE_TRANSITION_NONE",
] as const;

export type TransitionName = "slide" | "fade" | "zoom" | "none";
export const TRANSITION_NUM = { unspecified: 0, slide: 1, fade: 2, zoom: 3, none: 4 } as const;

export const KIND = { none: 0, hid: 1, host: 2, folder: 3, toggle: 4, widget: 5, encoder: 6 } as const;
export const MODIFIER = { ctrl: 1, shift: 2, alt: 4, gui: 8 } as const;

/** Enum value as a number: proto3 JSON allows the name or the number. Unknown names give -1. */
export function enumNumber(value: unknown, names: readonly string[]): number {
  if (value === undefined || value === null) return 0;
  if (typeof value === "number") return value;
  if (typeof value === "string") return names.indexOf(value);
  return -1;
}
