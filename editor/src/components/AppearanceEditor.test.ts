// @vitest-environment happy-dom
import { readFileSync } from "node:fs";
import { resolve } from "node:path";
import { flushSync, mount, unmount } from "svelte";
import { afterEach, expect, test } from "vitest";
import { CATALOGS, type MessageKey } from "../lib/i18n";
import { setTransition, setWallpaper, transitionName } from "../lib/model/commands";
import type { LayoutDoc, TransitionName } from "../lib/model/types";
import type { Editor } from "../lib/store/editor.svelte";
import { WALLPAPERS, wallpaperById } from "../lib/wallpapers";
import AppearanceEditor from "./AppearanceEditor.svelte";

let app: Record<string, unknown> | undefined;
afterEach(() => {
  if (app) void unmount(app);
  app = undefined;
  document.body.innerHTML = "";
});

test("all 24 editor wallpapers stay 1-to-1 in sync with firmware/src/ui/deck_wallpaper.c and i18n", () => {
  expect(WALLPAPERS.length).toBe(24);
  const fw = readFileSync(resolve(process.cwd(), "../firmware/src/ui/deck_wallpaper.c"), "utf8");
  const matches = [...fw.matchAll(/\{"(wp:[a-z_]+)",\s*WP_(ORBS|RINGS|RIBBONS|HORIZON),\s*0x([0-9A-Fa-f]{6}),\s*0x([0-9A-Fa-f]{6}),\s*0x([0-9A-Fa-f]{6}),\s*0x([0-9A-Fa-f]{6})\}/g)];
  expect(matches.length).toBe(WALLPAPERS.length);

  const seen = new Set<string>();
  matches.forEach((m, i) => {
    const wp = WALLPAPERS[i]!;
    expect(wp.id).toBe(m[1]);
    expect(wp.id.length).toBeLessThanOrEqual(23);
    expect(seen.has(wp.id)).toBe(false);
    seen.add(wp.id);
    expect(wp.family).toBe(m[2]!.toLowerCase());
    expect(wp.bg).toBe(Number.parseInt(m[3]!, 16));
    expect(wp.c1).toBe(Number.parseInt(m[4]!, 16));
    expect(wp.c2).toBe(Number.parseInt(m[5]!, 16));
    expect(wp.c3).toBe(Number.parseInt(m[6]!, 16));
    expect(wallpaperById(wp.id)).toBe(wp);
    const key = `editor.wallpaper.item.${wp.slug}` as MessageKey;
    expect(CATALOGS.en[key]).toBeTruthy();
    expect(CATALOGS.de[key]).toBeTruthy();
    expect(CATALOGS.uk[key]).toBeTruthy();
  });
});

test("wallpaper and transition commands update LayoutDoc cleanly", () => {
  let doc: LayoutDoc = { format: 1, pages: [{ pageId: "p1", name: "Home", tiles: [] }] };
  expect(transitionName(doc)).toBe("slide");
  doc = setWallpaper(doc, "wp:aurora");
  expect(doc.wallpaper).toBe("wp:aurora");
  doc = setWallpaper(doc, "");
  expect(doc.wallpaper).toBeUndefined();
  doc = setTransition(doc, "zoom");
  expect(doc.transition).toBe("PAGE_TRANSITION_ZOOM");
  expect(transitionName(doc)).toBe("zoom");
  doc = setTransition(doc, "none");
  expect(transitionName(doc)).toBe("none");
});

test("AppearanceEditor filters 24 wallpapers, selects wallpaper, and switches transitions", () => {
  let wallpaper = "";
  let transition: TransitionName = "slide";
  const ed = {
    t: (key: string) => key,
    get wallpaper() {
      return wallpaper;
    },
    get transition() {
      return transition;
    },
    setWallpaper(w: string) {
      wallpaper = w;
    },
    setTransition(t: TransitionName) {
      transition = t;
    },
  } as unknown as Editor;

  app = mount(AppearanceEditor, { target: document.body, props: { ed } });
  // All view: Solid dark + 24 abstract wallpapers = 25 swatches.
  expect(document.querySelectorAll(".wp-swatch").length).toBe(25);

  // Filter to Orbs: 6 swatches.
  const orbsTab = Array.from(document.querySelectorAll<HTMLButtonElement>(".wp-tab")).find((b) =>
    b.textContent?.includes("editor.wallpaper.family.orbs"),
  )!;
  orbsTab.click();
  flushSync();
  expect(document.querySelectorAll(".wp-swatch").length).toBe(6);

  // Pick Aurora.
  const aurora = document.querySelector<HTMLButtonElement>('.wp-swatch[aria-label="editor.wallpaper.item.aurora"]')!;
  aurora.click();
  flushSync();
  expect(wallpaper).toBe("wp:aurora");

  // Pick Lift (zoom) transition.
  const zoomBtn = Array.from(document.querySelectorAll<HTMLButtonElement>('.segmented button')).find((b) =>
    b.textContent?.includes("editor.transition.zoom"),
  )!;
  zoomBtn.click();
  flushSync();
  expect(transition).toBe("zoom");
});
