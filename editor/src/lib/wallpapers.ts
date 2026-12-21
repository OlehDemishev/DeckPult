// 24 curated dark-studio abstract wallpapers across 4 families.
// Kept 1-to-1 in sync with firmware/src/ui/deck_wallpaper.c (same IDs, families, and RGB colors).

export type WallpaperFamily = "orbs" | "rings" | "ribbons" | "horizon";

export interface WallpaperDef {
  readonly id: string;
  readonly slug: string;
  readonly family: WallpaperFamily;
  readonly bg: number;
  readonly c1: number;
  readonly c2: number;
  readonly c3: number;
}

export const WALLPAPER_FAMILIES: readonly WallpaperFamily[] = ["orbs", "rings", "ribbons", "horizon"];

export const WALLPAPERS: readonly WallpaperDef[] = [
  // 1. Orbs (luminous soft spheres)
  { id: "wp:aurora", slug: "aurora", family: "orbs", bg: 0x07131a, c1: 0x00d4ff, c2: 0x10b981, c3: 0x3b82f6 },
  { id: "wp:nebula", slug: "nebula", family: "orbs", bg: 0x0d0818, c1: 0x8b5cf6, c2: 0xec4899, c3: 0x6366f1 },
  { id: "wp:ember", slug: "ember", family: "orbs", bg: 0x140b09, c1: 0xf59e0b, c2: 0xef4444, c3: 0xfbbf24 },
  { id: "wp:ocean", slug: "ocean", family: "orbs", bg: 0x06101e, c1: 0x38bdf8, c2: 0x2563eb, c3: 0x14b8a6 },
  { id: "wp:sakura", slug: "sakura", family: "orbs", bg: 0x140b14, c1: 0xf472b6, c2: 0xfb923c, c3: 0xc084fc },
  { id: "wp:emerald", slug: "emerald", family: "orbs", bg: 0x061410, c1: 0x34d399, c2: 0x059669, c3: 0x84cc16 },
  // 2. Rings (concentric radar arcs)
  { id: "wp:cobalt_rings", slug: "cobalt_rings", family: "rings", bg: 0x09111e, c1: 0x3b82f6, c2: 0x60a5fa, c3: 0x1d4ed8 },
  { id: "wp:cyber_rings", slug: "cyber_rings", family: "rings", bg: 0x0d0a16, c1: 0x22d3ee, c2: 0xf43f5e, c3: 0x8b5cf6 },
  { id: "wp:gold_rings", slug: "gold_rings", family: "rings", bg: 0x11100c, c1: 0xeab308, c2: 0xd97706, c3: 0xfef08a },
  { id: "wp:mint_rings", slug: "mint_rings", family: "rings", bg: 0x091313, c1: 0x2dd4bf, c2: 0x06b6d4, c3: 0x34d399 },
  { id: "wp:crimson_rings", slug: "crimson_rings", family: "rings", bg: 0x140a0c, c1: 0xf43f5e, c2: 0xfb7185, c3: 0xe11d48 },
  { id: "wp:mono_rings", slug: "mono_rings", family: "rings", bg: 0x0c0e12, c1: 0x94a3b8, c2: 0xcbd5e1, c3: 0x475569 },
  // 3. Ribbons (architectural bands)
  { id: "wp:prism", slug: "prism", family: "ribbons", bg: 0x0b0d14, c1: 0x3b82f6, c2: 0xa855f7, c3: 0xf97316 },
  { id: "wp:sunset", slug: "sunset", family: "ribbons", bg: 0x160c12, c1: 0xfb7185, c2: 0xf59e0b, c3: 0x8b5cf6 },
  { id: "wp:glacier", slug: "glacier", family: "ribbons", bg: 0x081219, c1: 0x7dd3fc, c2: 0x22d3ee, c3: 0x3b82f6 },
  { id: "wp:matrix", slug: "matrix", family: "ribbons", bg: 0x07110c, c1: 0x22c55e, c2: 0x10b981, c3: 0xa3e635 },
  { id: "wp:copper", slug: "copper", family: "ribbons", bg: 0x140e0b, c1: 0xea580c, c2: 0xfbbf24, c3: 0xa8a29e },
  { id: "wp:indigo", slug: "indigo", family: "ribbons", bg: 0x0b0e1e, c1: 0x6366f1, c2: 0x818cf8, c3: 0x38bdf8 },
  // 4. Horizon (layered atmospheric waves)
  { id: "wp:midnight", slug: "midnight", family: "horizon", bg: 0x080d18, c1: 0x1d4ed8, c2: 0x0ea5e9, c3: 0x38bdf8 },
  { id: "wp:dusk", slug: "dusk", family: "horizon", bg: 0x120d1a, c1: 0x9333ea, c2: 0xec4899, c3: 0xf472b6 },
  { id: "wp:solar", slug: "solar", family: "horizon", bg: 0x140d08, c1: 0xf97316, c2: 0xfacc15, c3: 0xfb923c },
  { id: "wp:lagoon", slug: "lagoon", family: "horizon", bg: 0x071417, c1: 0x14b8a6, c2: 0x38bdf8, c3: 0x2dd4bf },
  { id: "wp:velvet", slug: "velvet", family: "horizon", bg: 0x160a10, c1: 0xe11d48, c2: 0xa855f7, c3: 0xfb7185 },
  { id: "wp:graphite", slug: "graphite", family: "horizon", bg: 0x0e1014, c1: 0x475569, c2: 0x94a3b8, c3: 0xcbd5e1 },
];

const BY_ID = new Map<string, WallpaperDef>(WALLPAPERS.map((w) => [w.id, w]));

export function wallpaperById(id: string | undefined): WallpaperDef | null {
  if (!id) return null;
  return BY_ID.get(id) ?? null;
}

export function hexColor(color: number): string {
  return `#${(color & 0xffffff).toString(16).padStart(6, "0")}`;
}
