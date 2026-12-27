import { describe, expect, it } from "vitest";
import { loadCredentials, parseCredentials } from "./credentials";
import { project, rubberband, spring, Velocity } from "./motion";
import { calendarDay, Dial, geometryOf, tileAt } from "./page";
import { fit } from "./screen";

const key = "A".repeat(42) + "8"; // 32 bytes
const given = `dp-02aabbccddee.${key}`;

describe("credentials", () => {
  it("reads the id and key of the address and keeps them", () => {
    const store = new Map<string, string>();
    const storage = { getItem: (k: string) => store.get(k) ?? null, setItem: (k: string, v: string) => void store.set(k, v) };
    expect(loadCredentials("", storage)).toBeNull();
    const found = loadCredentials(`#${given}`, storage)!;
    expect(found.deviceId).toBe("dp-02aabbccddee");
    expect(found.linkKey).toHaveLength(32);
    expect(loadCredentials("", storage)).toEqual(found);
  });
  it("refuses anything else", () => {
    for (const bad of ["", "x", `dp-02.${key}`, "dp-02aabbccddee.AAAA", "dp-02aabbccddee.%%%"]) expect(parseCredentials(bad)).toBeNull();
  });
});

describe("motion", () => {
  it("comes to rest without passing the target", () => {
    let s = { x: 100, v: 0 };
    for (let i = 0; i < 120; i++) {
      s = spring(s.x, s.v, 1 / 60);
      expect(s.x).toBeGreaterThanOrEqual(0);
    }
    expect(s.x).toBeLessThan(0.01);
  });
  it("starts with the finger's speed", () => {
    const { x } = spring(100, 500, 0.001);
    expect(x).toBeGreaterThan(100);
  });
  it("measures the last tenth of a second and forgets a resting finger", () => {
    const v = new Velocity();
    for (let t = 0; t <= 200; t += 10) v.add(t * 2, t);
    expect(v.at(200)).toBeCloseTo(2000);
    expect(v.at(300)).toBe(0);
  });
  it("gives way less and less", () => {
    expect(rubberband(100, 1000)).toBeLessThan(100);
    expect(rubberband(10_000, 1000)).toBeLessThan(1000);
    expect(project(1000)).toBeCloseTo(499);
  });
});

describe("screen", () => {
  it("fits an iPad mini and phones in both orientations", () => {
    expect(fit(1133, 744)).toMatchObject({ scale: 1, screen: { width: 1133, height: 744, screenClass: "large", round: false } });
    expect(fit(744, 1133).screen).toMatchObject({ width: 744, height: 1133, screenClass: "large" });
    expect(fit(956, 440).screen).toMatchObject({ height: 360, screenClass: "medium" });
    expect(fit(375, 812).screen).toMatchObject({ width: 360, screenClass: "medium" });
  });
});

describe("page", () => {
  const page = { pageId: "a", tiles: [{ keyId: "x", col: 1, row: 0, colSpan: 2 }] };
  it("finds the tile under a finger", () => {
    const geo = geometryOf(fit(1133, 744).screen, page);
    const box = geo.tiles[0]!;
    expect(tileAt(geo, box.x + box.w - 1, box.y + 1)).toBe(box);
    expect(tileAt(geo, box.x - 1, box.y + 1)).toBeUndefined();
  });
  it("knows a month", () => {
    expect(calendarDay("month:2026-12-27/0")).toEqual({ year: 2026, month: 12, day: 27 });
    expect(calendarDay("12:30")).toBeNull();
  });
  it("turns dials like the board", () => {
    const plain = new Dial(null, 200);
    expect([plain.move(21), plain.move(45), plain.move(-23)]).toEqual([0, 2, -3]);
    const slider = new Dial(92, 200);
    expect(slider.move(500)).toBe(2);
    expect(slider.level).toBe(100);
    expect(slider.move(0)).toBe(-2);
    expect(slider.level).toBe(92);
  });
});
