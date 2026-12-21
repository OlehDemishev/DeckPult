import { describe, expect, test } from "vitest";
import { KEYS, keyByCode, keyByUsage, modifierNames, recordKey } from "./keys";
import { isUsTypeable, usAsciiProblems } from "./text";

const ev = (code: string, mods: Partial<Record<"ctrlKey" | "shiftKey" | "altKey" | "metaKey", boolean>> = {}) => ({
  code, ctrlKey: false, shiftKey: false, altKey: false, metaKey: false, ...mods,
});

describe("keys", () => {
  test("positions map to HID usages both ways", () => {
    expect(keyByCode("KeyA")?.usage).toBe(0x04);
    expect(keyByCode("Space")?.usage).toBe(0x2c);
    expect(keyByCode("F13")?.usage).toBe(0x68);
    expect(keyByUsage(0x28)?.code).toBe("Enter");
    const usages = KEYS.map((k) => k.usage);
    expect(new Set(usages).size).toBe(usages.length);
    expect(usages.every((u) => u > 0 && u < 0xe0)).toBe(true);
  });
  test("recording collects modifiers and keys, at most six", () => {
    let r = { modifiers: 0, keycodes: [] as number[], unknown: false };
    r = recordKey(r, ev("MetaLeft", { metaKey: true }));
    r = recordKey(r, ev("ShiftLeft", { metaKey: true, shiftKey: true }));
    r = recordKey(r, ev("Digit4", { metaKey: true, shiftKey: true }));
    expect(r).toEqual({ modifiers: 8 | 2, keycodes: [0x21], unknown: false });
    for (const c of ["KeyA", "KeyB", "KeyC", "KeyD", "KeyE", "KeyF", "KeyG"]) r = recordKey(r, ev(c));
    expect(r.keycodes).toHaveLength(6);
    expect(recordKey(r, ev("Fn")).unknown).toBe(true);
  });
  test("modifier order per platform", () => {
    expect(modifierNames(15, "macos")).toEqual(["ctrl", "alt", "shift", "gui"]);
    expect(modifierNames(15, "windows")).toEqual(["gui", "ctrl", "alt", "shift"]);
  });
});

describe("text typed as a US keyboard", () => {
  test("ASCII, Enter and Tab pass", () => {
    expect(isUsTypeable("a")).toBe(true);
    expect(isUsTypeable("\n")).toBe(true);
    expect(isUsTypeable("~")).toBe(true);
    expect(usAsciiProblems("Hello, world!\n\t")).toEqual([]);
  });
  test("everything else is listed once", () => {
    expect(usAsciiProblems("Grüße ü € 👋")).toEqual(["ü", "ß", "€", "👋"]);
  });
});
