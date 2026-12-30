// Board profiles from ../boards, bundled at build time.
export interface BoardProfile {
  id: string;
  name: string;
  tier?: number;
  display: { size_in: number; width: number; height: number; shape: "rect" | "round" };
  capabilities?: { usb_hid?: boolean; ble?: boolean; wifi?: boolean };
  screen_class?: "small" | "medium" | "large";
}

/** Board id of a tablet or phone (D-090): it has no profile, and the computer presses its keys. */
export const WEB_DECK = "web-deck";

const modules = import.meta.glob<BoardProfile>("../../../boards/*.json", { eager: true, import: "default" });

export const BOARDS: BoardProfile[] = Object.values(modules).sort((a, b) => a.display.size_in - b.display.size_in);

export function boardById(id: string): BoardProfile | undefined {
  return BOARDS.find((b) => b.id === id);
}

/** Diagonal (rectangular) or diameter (round) in inches, if the board is known. */
export function screenInches(id: string): number | undefined {
  return boardById(id)?.display.size_in;
}
