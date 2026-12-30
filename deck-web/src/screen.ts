// The size of the web deck in deck pixels. Decks are drawn for screens of about 360 (medium) or 744 (large) pixels on
// their short side; a device with more shows the same, only bigger.
import { type Screen, screenOf } from "../../editor/src/lib/geometry/screen";

const MEDIUM = 360;
const LARGE = 744;

export interface Fit {
  screen: Screen;
  /** CSS pixels per deck pixel. */
  scale: number;
}

export function fit(width: number, height: number): Fit {
  const short = Math.min(width, height);
  const scale = short < 480 ? Math.max(short / MEDIUM, 0.8) : Math.max(short / LARGE, 1);
  const size = { width: Math.round(width / scale), height: Math.round(height / scale) };
  return { scale, screen: screenOf({ boardId: "web-deck", ...size, shape: "rect" }) };
}
