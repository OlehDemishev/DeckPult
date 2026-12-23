import { expect, test } from "vitest";
import { daysIn, isCalendar, monthView, weekday } from "./calendar";
import type { Screen } from "./screen";

const names = {
  months: ["January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"],
  weekdays: ["Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"],
};
const desk: Screen = { width: 480, height: 320, round: false, screenClass: "medium" };
const tile = { x: 0, y: 0, w: 180, h: 180, circle: false };
const today = { year: 2026, month: 12, day: 23 };

test("days and weekdays", () => {
  expect([daysIn(2026, 2), daysIn(2028, 2), daysIn(2100, 2), daysIn(2026, 12)]).toEqual([28, 29, 28, 31]);
  expect(weekday(today)).toBe(2);
  expect(weekday({ year: 2028, month: 2, day: 29 })).toBe(1);
});

test("a tile shows the name on the left, the weekdays and every day, today on its mark", () => {
  const v = monthView(desk, tile, today, names)!;
  expect(v.full).toBe(false);
  expect(v.arrows).toEqual([]);
  expect(v.texts[0]).toMatchObject({ text: "December", ink: "red", align: "left" });
  expect(v.texts.slice(1, 8).map((t) => t.text)).toEqual(names.weekdays);
  const days = v.texts.slice(8);
  expect(days).toHaveLength(31);
  expect(days[0]!.x).toBe(v.texts[2]!.x); // 1 December 2026 is a Tuesday
  const mark = days[22]!;
  expect(mark).toMatchObject({ text: "23", ink: "white" });
  expect(Math.abs(mark.x + mark.w / 2 - (v.today.x + v.today.w / 2))).toBeLessThanOrEqual(1);
  expect(Math.abs(mark.y + mark.h / 2 - (v.today.y + v.today.h / 2))).toBeLessThanOrEqual(1);
  expect(days[4]!.ink).toBe("muted"); // the 5th, a Saturday
});

test("a month over six weeks stays inside the tile", () => {
  const v = monthView(desk, tile, { year: 2026, month: 8, day: 31 }, names)!;
  for (const t of v.texts) expect(t.y + t.h).toBeLessThanOrEqual(tile.h);
});

test("a tile as wide as the page has the year and arrows", () => {
  const v = monthView(desk, { x: 12, y: 40, w: 456, h: 268, circle: false }, today, names)!;
  expect(v.full).toBe(true);
  expect(v.texts[0]!.text).toBe("December 2026");
  expect(v.arrows.map((a) => a.iconId)).toEqual(["sym:left", "sym:right"]);
});

test("no room for a month in one cell or on a round key", () => {
  expect(monthView(desk, { ...tile, w: 84, h: 84 }, today, names)).toBeNull();
  expect(monthView(desk, { ...tile, circle: true }, today, names)).toBeNull();
});

test("only the system plugin's calendar counts", () => {
  expect(isCalendar({ kind: "plugin", pluginId: "system-media", actionId: "calendar", params: {} })).toBe(true);
  expect(isCalendar({ kind: "plugin", pluginId: "system-media", actionId: "clock", params: {} })).toBe(false);
  expect(isCalendar(null)).toBe(false);
});
