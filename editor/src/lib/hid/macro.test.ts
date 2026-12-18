import { expect, test } from "vitest";
import { createMacroSession, MAX_MACRO_STEPS, recordMacroKey } from "./macro";
import { MODIFIER } from "../model/types";

test("recordMacroKey captures chords with rounded delays and skips modifier-only and repeat events", () => {
  let s = createMacroSession(true);
  // Modifier-only ignored
  s = recordMacroKey(s, { code: "MetaLeft", ctrlKey: false, shiftKey: false, altKey: false, metaKey: true }, 100);
  expect(s.steps).toHaveLength(0);

  // Cmd+C
  s = recordMacroKey(s, { code: "KeyC", ctrlKey: false, shiftKey: false, altKey: false, metaKey: true }, 100);
  expect(s.steps).toHaveLength(1);
  expect(s.steps[0]!.action.hotkey).toEqual({ modifiers: MODIFIER.gui, keycodes: [0x06] });

  // Auto-repeat ignored
  s = recordMacroKey(s, { code: "KeyC", ctrlKey: false, shiftKey: false, altKey: false, metaKey: true, repeat: true }, 200);
  expect(s.steps).toHaveLength(1);

  // Cmd+V 240 ms later -> previous delay rounded to 250 ms
  s = recordMacroKey(s, { code: "KeyV", ctrlKey: false, shiftKey: false, altKey: false, metaKey: true }, 340);
  expect(s.steps).toHaveLength(2);
  expect(s.steps[0]!.delayMs).toBe(250);
  expect(s.steps[1]!.action.hotkey).toEqual({ modifiers: MODIFIER.gui, keycodes: [0x19] });
  expect(s.steps[1]!.delayMs).toBe(0);
});

test("recordMacroKey respects MAX_MACRO_STEPS and recordDelays=false", () => {
  let s = createMacroSession(false);
  for (let i = 0; i < MAX_MACRO_STEPS + 5; i++) {
    s = recordMacroKey(s, { code: "KeyA", ctrlKey: false, shiftKey: false, altKey: false, metaKey: false }, i * 500);
  }
  expect(s.steps).toHaveLength(MAX_MACRO_STEPS);
  expect(s.steps.every((st) => st.delayMs === 0)).toBe(true);
});
