// The month in a tile: a port of firmware/src/deck/deck_calendar.c and of month_show() and month_draw() in
// firmware/src/ui/deck_ui.c (D-057). All numbers are deck pixels.
import type { HostAction } from "../bridge/types";
import { type Rect, metricsFor } from "./layout";
import type { Screen } from "./screen";
import { type DeckFont, deckFont } from "./text";

const div = (a: number, b: number) => Math.trunc(a / b);

export interface Day {
  year: number;
  /** 1 to 12. */
  month: number;
  day: number;
}

/** Whether a tile gets the month from the calendar of the system plugin. */
export const isCalendar = (action: HostAction | null): boolean =>
  action?.kind === "plugin" && action.pluginId === "system-media" && action.actionId === "calendar";

export const dayOf = (date: Date): Day => ({ year: date.getFullYear(), month: date.getMonth() + 1, day: date.getDate() });

export function daysIn(year: number, month: number): number {
  return new Date(Date.UTC(year, month, 0)).getUTCDate();
}

/** 0 = Monday. */
export function weekday({ year, month, day }: Day): number {
  return (new Date(Date.UTC(year, month - 1, day)).getUTCDay() + 6) % 7;
}

export type MonthInk = "text" | "muted" | "red" | "white";

export interface MonthText extends Rect {
  text: string;
  font: DeckFont;
  ink: MonthInk;
  align: "left" | "center";
}

export interface MonthView {
  /** The tile fills the page: arrows lead to the other months. */
  full: boolean;
  texts: MonthText[];
  arrows: Array<Rect & { iconId: string }>;
  today: Rect;
}

export interface MonthNames {
  /** 12 names. */
  months: string[];
  /** 7 names, Monday first. */
  weekdays: string[];
}

/** Where everything is, relative to the tile; null if the tile has no room for a month (it shows the day instead). */
export function monthView(screen: Screen, box: Rect & { circle: boolean }, today: Day, names: MonthNames): MonthView | null {
  const m = metricsFor(screen.screenClass);
  const small = deckFont(m.text);
  const title = deckFont(m.title);
  const lh = small.lineHeight;
  if (box.circle || box.w < 9 * lh || box.h < 9 * lh) return null;
  const full = box.w > div(screen.width * 3, 4);
  const inset = div(Math.min(box.w, box.h), full ? 20 : 24);
  const w = box.w - 2 * inset;
  const h = box.h - 2 * inset;
  const head = full ? div(h, 7) : lh + 2;
  const lead = weekday({ ...today, day: 1 });
  const days = daysIn(today.year, today.month);
  const weeks = Math.max(5, div(lead + days + 6, 7));
  const row = div(h - head, weeks + 1);
  const cell = div(w, 7);
  const x0 = inset + div(w - 7 * cell, 2);
  const font = full && title.lineHeight <= row ? title : small;

  const texts: MonthText[] = [];
  const put = (text: string, f: DeckFont, ink: MonthInk, x: number, y: number, tw: number, th: number, align: MonthText["align"] = "center") =>
    texts.push({ text, font: f, ink, align, x, y: y + div(th - f.lineHeight, 2), w: tw, h: f.lineHeight });
  const name = names.months[today.month - 1] ?? "";
  const arrows: MonthView["arrows"] = [];
  if (full) {
    put(`${name} ${today.year}`, title, "red", inset, inset, w, head);
    arrows.push({ iconId: "sym:left", x: x0, y: inset, w: cell, h: head }, { iconId: "sym:right", x: x0 + 6 * cell, y: inset, w: cell, h: head });
  } else {
    put(name, small, "red", x0 + div(cell, 5), inset, w, head, "left");
  }
  for (let i = 0; i < 7; i++) put(names.weekdays[i] ?? "", small, "muted", x0 + i * cell, inset + head, cell, row);
  let mark: Rect = { x: 0, y: 0, w: 0, h: 0 };
  for (let d = 1; d <= days; d++) {
    const at = lead + d - 1;
    const x = x0 + (at % 7) * cell;
    const y = inset + head + (div(at, 7) + 1) * row;
    if (d === today.day) {
      const s = Math.min(cell, row + 4, div(font.lineHeight * 3, 2));
      mark = { x: x + div(cell - s, 2), y: y + div(row - s, 2), w: s, h: s };
    }
    put(String(d), font, d === today.day ? "white" : at % 7 >= 5 ? "muted" : "text", x, y, cell, row);
  }
  return { full, texts, arrows, today: mark };
}
