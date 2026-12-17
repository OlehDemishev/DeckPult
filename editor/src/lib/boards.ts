// Board profiles from ../boards, bundled at build time.
export interface BoardProfile {
  id: string;
  name: string;
  display: { size_in: number; width: number; height: number; shape: "rect" | "round" };
}

const modules = import.meta.glob<BoardProfile>("../../../boards/*.json", { eager: true, import: "default" });

export const BOARDS: BoardProfile[] = Object.values(modules).sort((a, b) => a.display.size_in - b.display.size_in);

/** Outline size in CSS px at a fixed scale, so boards appear at their true relative size and aspect ratio. */
export function outlineSize(board: BoardProfile, pxPerInch = 56): { width: number; height: number } {
  const { size_in, width, height, shape } = board.display;
  // A round display's size is its diameter; a rectangular one's is its diagonal.
  const diagonalPx = shape === "round" ? Math.max(width, height) : Math.hypot(width, height);
  const scale = (size_in * pxPerInch) / diagonalPx;
  return { width: Math.round(width * scale), height: Math.round(height * scale) };
}
