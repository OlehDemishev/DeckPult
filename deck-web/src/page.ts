// What is where on a page, for drawing it and for finding what a finger touches.
import type { Day } from "../../editor/src/lib/geometry/calendar";
import { layoutPage, type PageGeometry, type TileBox } from "../../editor/src/lib/geometry/layout";
import type { Screen } from "../../editor/src/lib/geometry/screen";
import { pageMode, placeOf } from "../../editor/src/lib/model/doc";
import type { Page } from "../../editor/src/lib/model/types";

export function geometryOf(screen: Screen, page: Page, ringPage = 0): PageGeometry {
  return layoutPage(screen, { mode: pageMode(page), cols: page.cols ?? 0, rows: page.rows ?? 0, tiles: (page.tiles ?? []).map(placeOf) }, { ringPage });
}

/** The tile at a point of the page. */
export function tileAt(geo: PageGeometry, x: number, y: number): TileBox | undefined {
  return geo.tiles.find((b) => {
    if (b.circle) return Math.hypot(x - b.x - b.w / 2, y - b.y - b.h / 2) <= b.w / 2;
    return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h;
  });
}

/** "month:2026-12-27/0": the tile shows a month (deck_calendar.c). */
export function calendarDay(value: string | undefined): Day | null {
  const m = /^month:(\d{4})-(\d\d)-(\d\d)\/\d$/.exec(value ?? "");
  return m ? { year: Number(m[1]), month: Number(m[2]), day: Number(m[3]) } : null;
}

/** A dial under a finger: the rules of dial_event() in firmware/src/ui/deck_ui.c. */
export class Dial {
  static readonly STEP_PX = 22;
  static readonly STEP_PERCENT = 5;
  private steps = 0;
  /** What to show meanwhile; null for a dial without a level. */
  level: number | null;

  constructor(
    /** 0 to 100; null: a dial without a level. */
    private readonly from: number | null,
    private readonly width: number,
  ) {
    this.level = from;
  }

  /** `distance`: to the right or up, in deck pixels, from where the turn began. Returns the new steps. */
  move(distance: number): number {
    const slider = this.from !== null;
    const px = slider ? Math.max(7, Math.trunc((this.width * Dial.STEP_PERCENT) / 100)) : Dial.STEP_PX;
    let steps = Math.trunc(distance / px);
    if (this.from !== null) {
      const up = (d: number) => Math.trunc((d + Dial.STEP_PERCENT - 1) / Dial.STEP_PERCENT);
      steps = Math.min(up(100 - this.from), Math.max(-up(this.from), steps));
      this.level = Math.min(100, Math.max(0, this.from + steps * Dial.STEP_PERCENT));
    }
    const delta = steps - this.steps;
    this.steps = steps;
    return delta;
  }
}
