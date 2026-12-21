// Macro recorder state machine: captures a sequence of HID hotkey chords with optional inter-step delays.
import { MAX_KEYCODES, type Step } from "../model/doc";
import type { Hotkey } from "../model/types";
import { recordKey, type Recording } from "./keys";

export type MacroKeyEvent = Parameters<typeof recordKey>[1] & { repeat?: boolean };

export const MAX_MACRO_STEPS = 16;

export interface MacroSession {
  steps: Step[];
  lastAt: number | null;
  recordDelays: boolean;
}

export function createMacroSession(recordDelays = true): MacroSession {
  return { steps: [], lastAt: null, recordDelays };
}

/**
 * Feeds one `keydown` event into a running macro session.
 * Pure modifier presses are ignored until a non-modifier key is pressed with them.
 * Repeated auto-repeat events (`e.repeat`) are ignored so holding a key doesn't spam steps.
 */
export function recordMacroKey(session: MacroSession, event: MacroKeyEvent, nowMs: number): MacroSession {
  if (event.repeat || session.steps.length >= MAX_MACRO_STEPS) return session;
  const rec: Recording = recordKey({ modifiers: 0, keycodes: [], unknown: false }, event, MAX_KEYCODES);
  if (rec.keycodes.length === 0) return session;

  const hotkey: Hotkey = {};
  if (rec.modifiers) hotkey.modifiers = rec.modifiers;
  hotkey.keycodes = rec.keycodes;

  const steps = session.steps.slice();
  if (steps.length > 0 && session.recordDelays && session.lastAt !== null) {
    const raw = Math.max(0, nowMs - session.lastAt);
    const rounded = Math.round(raw / 50) * 50;
    const delayMs = rounded >= 50 ? Math.min(5000, rounded) : 0;
    steps[steps.length - 1] = { ...steps[steps.length - 1]!, delayMs };
  }
  steps.push({ action: { hotkey }, delayMs: 0 });
  return { ...session, steps, lastAt: nowMs };
}
