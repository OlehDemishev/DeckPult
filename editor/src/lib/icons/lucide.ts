// The bundled icon library (Lucide). The data is a separate chunk, loaded the first time the library is opened.
import type { IconNode } from "./lucide-data";

export interface Library {
  names: string[];
  nodes: Record<string, IconNode>;
  tags: Record<string, string[]>;
}

let loading: Promise<Library> | null = null;

export function loadLibrary(): Promise<Library> {
  loading ??= import("./lucide-data").then((m) => ({ names: Object.keys(m.ICON_NODES).sort(), nodes: m.ICON_NODES, tags: m.ICON_TAGS }));
  return loading;
}

/** Names that match every word of the query, by name first, then by tag. */
export function search(lib: Library, query: string): string[] {
  const words = query.toLowerCase().split(/\s+/).filter(Boolean);
  if (!words.length) return lib.names;
  const byName: string[] = [];
  const byTag: string[] = [];
  for (const name of lib.names) {
    const tags = lib.tags[name] ?? [];
    if (words.every((w) => name.includes(w))) byName.push(name);
    else if (words.every((w) => name.includes(w) || tags.some((t) => t.includes(w)))) byTag.push(name);
  }
  return [...byName, ...byTag];
}

const ATTR = /^[a-z][a-z0-9-]*$/i;
const esc = (v: string) => v.replace(/&/g, "&amp;").replace(/"/g, "&quot;").replace(/</g, "&lt;");

/** An SVG document for one icon, drawn in `color` (#rrggbb). Only drawn through <img>, never put into the page. */
export function iconSvg(node: IconNode, color: string, strokeWidth = 2): string {
  const body = node
    .filter(([tag]) => ["path", "circle", "rect", "line", "polyline", "polygon", "ellipse"].includes(tag))
    .map(([tag, attrs]) => `<${tag} ${Object.entries(attrs).filter(([k]) => ATTR.test(k) && k !== "key" && !/^on/i.test(k) && !/href/i.test(k)).map(([k, v]) => `${k}="${esc(String(v))}"`).join(" ")}/>`)
    .join("");
  return `<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" stroke="${esc(color)}" stroke-width="${strokeWidth}" stroke-linecap="round" stroke-linejoin="round">${body}</svg>`;
}

export function svgDataUrl(svg: string): string {
  return "data:image/svg+xml;charset=utf-8," + encodeURIComponent(svg);
}
