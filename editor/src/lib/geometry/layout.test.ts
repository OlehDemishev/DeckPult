// The parts of a tile that only live values bring: tile_ring(), value_font() and the bar of deck_ui.c.
import { expect, test } from "vitest";
import { ringButtonValue, ringContent, tileContent } from "./layout";
import type { Screen } from "./screen";

const desk: Screen = { width: 480, height: 320, round: false, screenClass: "medium" };
const cell = { x: 0, y: 0, w: 82, h: 82, circle: false };

test("a level is a ring around its number, without the percent sign, over the label", () => {
  const r = ringContent(desk, cell, "29%", "CPU")!;
  expect(r.ring).toEqual({ x: 14, y: 6, w: 54, h: 54 });
  expect(r.stroke).toBe(6);
  expect(r.value).toMatchObject({ text: "29" });
  expect(Math.abs(r.value.y + r.value.h / 2 - (r.ring.y + r.ring.h / 2))).toBeLessThanOrEqual(1);
  expect(r.label).toMatchObject({ y: 60, h: 16 });
  expect(r.labelLine).toBe("CPU");
});

test("no ring on a round key, without room, or for a text too long for it", () => {
  expect(ringContent(desk, { ...cell, circle: true }, "29%", "")).toBeNull();
  expect(ringContent(desk, { ...cell, w: 36, h: 36 }, "29%", "")).toBeNull();
  expect(ringContent(desk, cell, "not a percentage", "")).toBeNull();
});

test("digits alone are large if they fit, other values have the title's size", () => {
  const wide = { ...cell, w: 174 };
  expect(tileContent(desk, wide, { label: "Wed 23 Dec", icon: null, valueText: "10:09" }).valueFont.size).toBe(40);
  expect(tileContent(desk, wide, { label: "Uptime", icon: null, valueText: "3d 4h" }).valueFont.size).toBe(20);
  expect(tileContent(desk, cell, { label: "", icon: null, valueText: "12:34:56" }).valueFont.size).toBe(20);
});

test("a bar takes its room at the bottom, a dial a thicker one", () => {
  const plain = tileContent(desk, cell, { label: "Lamp", icon: null, valueText: "40%" });
  const bar = tileContent(desk, cell, { label: "Lamp", icon: null, valueText: "40%", progress: true });
  const dial = tileContent(desk, cell, { label: "Lamp", icon: null, valueText: "40%", progress: true, dial: true });
  expect(plain.bar).toBeNull();
  expect(bar.bar).toEqual({ x: 9, y: 72, w: 64, h: 4 });
  expect(dial.bar!.h).toBe(13);
  expect(dial.label!.y + dial.label!.h).toBeLessThanOrEqual(dial.bar!.y);
});

test("a round key drops the percent sign only next to its rim", () => {
  const round: Screen = { width: 240, height: 240, round: true, screenClass: "small" };
  expect(ringButtonValue(round, 56, "73%", true).text).toBe("73");
  expect(ringButtonValue(round, 56, "73%", false).text).toBe("73%");
});
