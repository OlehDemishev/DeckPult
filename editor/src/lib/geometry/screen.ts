// Screen classes, automatic page mode and grid: a port of firmware/src/deck/deck_default.c and deck_core.c.
import { BOARDS } from "../boards";

export type ScreenClass = "small" | "medium" | "large";
export type Mode = "grid" | "ring" | "carousel" | "single";

export interface Screen {
  width: number;
  height: number;
  round: boolean;
  screenClass: ScreenClass;
}

/** Firmware limits (deck_core.c GRID_MAX_COLS / GRID_MAX_ROWS). */
export const GRID_MAX_COLS = 8;
export const GRID_MAX_ROWS = 8;

/** Icon square by screen class (docs/EDITOR.md, "Size"). */
export const ICON_SIZE: Record<ScreenClass, number> = { small: 32, medium: 48, large: 80 };

/**
 * The screen of a deck. The bridge's Device has no screen class, so it comes from the bundled board profile; a board
 * this build does not know is classed by its resolution.
 */
export function screenOf(device: { boardId: string; width: number; height: number; shape: string }): Screen {
  const board = BOARDS.find((b) => b.id === device.boardId);
  const round = device.shape === "round";
  let screenClass: ScreenClass;
  if (board?.screen_class) screenClass = board.screen_class;
  else {
    const short = Math.min(device.width, device.height);
    screenClass = short >= 480 ? "large" : short >= 300 ? "medium" : "small";
  }
  return { width: device.width, height: device.height, round, screenClass };
}

/** How far a deck can be turned clockwise from its native position (docs/EDITOR.md, D-046). */
export const ROTATIONS = [0, 90, 180, 270] as const;
export type Rotation = (typeof ROTATIONS)[number];

/** The screen as it stands: a quarter turn swaps width and height. */
export function turned(screen: Screen, rotation: Rotation): Screen {
  return rotation % 180 ? { ...screen, width: screen.height, height: screen.width } : screen;
}

/** deck_auto_mode */
export function autoMode(screen: Screen): Mode {
  if (screen.screenClass !== "small") return "grid";
  return screen.round ? "ring" : "carousel";
}

/** deck_auto_grid */
export function autoGrid(screen: Screen): { cols: number; rows: number } {
  let major = 3;
  let minor = 2;
  if (screen.screenClass === "large") {
    major = 5;
    minor = 3;
  } else if (screen.screenClass === "medium" && Math.min(screen.width, screen.height) >= 320) {
    major = 4;
    minor = 3;
  }
  const landscape = screen.width >= screen.height;
  return landscape ? { cols: major, rows: minor } : { cols: minor, rows: major };
}

/** deck_page_grid: the grid the deck uses for a page with these cols/rows (0 = automatic). */
export function pageGrid(screen: Screen, cols: number, rows: number): { cols: number; rows: number } {
  const auto = autoGrid(screen);
  return {
    cols: cols ? Math.min(cols, GRID_MAX_COLS) : auto.cols,
    rows: rows ? Math.min(rows, GRID_MAX_ROWS) : auto.rows,
  };
}
