// Portable preset export and import (JSON). Strips device-specific layoutId/revision so a file can be imported onto
// any DeckPult board and reflowed to its grid.
import { cloneJson, ID_PATTERN, MAX_PAGES } from "../model/doc";
import type { LayoutDoc } from "../model/types";

export interface ExportedPreset {
  format: 1;
  name?: string;
  exportedAt?: string;
  layout: LayoutDoc;
}

export function exportLayoutJson(doc: LayoutDoc, name = ""): string {
  const clean: LayoutDoc = cloneJson({
    format: 1,
    ...(doc.startPageId ? { startPageId: doc.startPageId } : {}),
    ...(doc.rotation ? { rotation: doc.rotation } : {}),
    ...(doc.wallpaper ? { wallpaper: doc.wallpaper } : {}),
    ...(doc.transition ? { transition: doc.transition } : {}),
    pages: doc.pages,
  });
  const payload: ExportedPreset = {
    format: 1,
    ...(name.trim() ? { name: name.trim() } : {}),
    exportedAt: new Date().toISOString(),
    layout: clean,
  };
  return JSON.stringify(payload, null, 2) + "\n";
}

export type ImportResult = { ok: true; doc: LayoutDoc; name: string } | { ok: false; reason: string };

export function parseImportedPreset(rawText: string): ImportResult {
  if (!rawText || rawText.length > 4 * 1024 * 1024) return { ok: false, reason: "file_too_large" };
  let parsed: unknown;
  try {
    parsed = JSON.parse(rawText);
  } catch {
    return { ok: false, reason: "invalid_json" };
  }
  if (!parsed || typeof parsed !== "object" || Array.isArray(parsed)) return { ok: false, reason: "invalid_format" };
  const obj = parsed as Record<string, unknown>;

  let rawLayout: unknown;
  let name = "";
  if ("layout" in obj && obj.layout && typeof obj.layout === "object") {
    if (obj.format !== undefined && obj.format !== 1) return { ok: false, reason: "unsupported_format" };
    rawLayout = obj.layout;
    if (typeof obj.name === "string") name = obj.name.trim();
  } else {
    rawLayout = obj;
  }

  if (!rawLayout || typeof rawLayout !== "object" || Array.isArray(rawLayout)) return { ok: false, reason: "invalid_format" };
  const layout = rawLayout as Record<string, unknown>;
  if (layout.format !== 1) return { ok: false, reason: "unsupported_format" };
  if (!Array.isArray(layout.pages) || layout.pages.length < 1 || layout.pages.length > MAX_PAGES) {
    return { ok: false, reason: "invalid_pages" };
  }

  const seenPages = new Set<string>();
  for (const p of layout.pages) {
    if (!p || typeof p !== "object" || Array.isArray(p)) return { ok: false, reason: "invalid_pages" };
    const page = p as Record<string, unknown>;
    if (typeof page.pageId !== "string" || !ID_PATTERN.test(page.pageId) || seenPages.has(page.pageId)) {
      return { ok: false, reason: "invalid_pages" };
    }
    seenPages.add(page.pageId);
    if (page.tiles !== undefined && !Array.isArray(page.tiles)) return { ok: false, reason: "invalid_pages" };
  }

  const doc: LayoutDoc = cloneJson({
    format: 1,
    ...(typeof layout.startPageId === "string" && seenPages.has(layout.startPageId) ? { startPageId: layout.startPageId } : {}),
    ...(typeof layout.rotation === "number" && [0, 90, 180, 270].includes(layout.rotation) ? { rotation: layout.rotation } : {}),
    ...(typeof layout.wallpaper === "string" ? { wallpaper: layout.wallpaper } : {}),
    ...(typeof layout.transition === "string" || typeof layout.transition === "number" ? { transition: layout.transition } : {}),
    pages: layout.pages as LayoutDoc["pages"],
  });

  return { ok: true, doc, name };
}

export function presetFileName(name: string): string {
  const slug = name
    .trim()
    .toLowerCase()
    .replace(/[^a-z0-9_-]+/g, "-")
    .replace(/^-+|-+$/g, "")
    .slice(0, 40);
  return `${slug || "deckpult-layout"}.deckpult.json`;
}
