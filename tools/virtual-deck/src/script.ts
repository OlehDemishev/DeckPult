// Scripted presses and checks for the virtual deck (see README "Scripts"). Browser-safe.
import type { Settings, VirtualDeck } from "./deck.js";

export interface TileExpectation {
  key: string;
  page?: string; // default: the current page
  label?: string;
  iconId?: string;
  bgColor?: number;
  valueText?: string;
  progress?: number;
  on?: boolean;
}

export interface Expectation {
  page?: string; // current page id
  layout?: string; // active layout id
  revision?: number; // active layout revision
  tile?: TileExpectation;
  settings?: Settings;
  icon?: { id: string; size?: number }; // a fully received icon
  hid?: string; // key id of the latest HID record
  hidCount?: number; // number of HID records so far
}

export type Step =
  | { press: string; long?: boolean }
  | { wait: number }
  | { expect: Expectation; timeoutMs?: number };

export const DEFAULT_EXPECT_TIMEOUT_MS = 2000;

export function parseScript(json: unknown): Step[] {
  if (!Array.isArray(json)) throw new Error("a script is a JSON array of steps");
  return json.map((step: unknown, i) => {
    const s = step as Record<string, unknown>;
    const ok =
      (typeof s?.press === "string" && (s.long === undefined || typeof s.long === "boolean")) ||
      (typeof s?.wait === "number" && s.wait >= 0) ||
      (typeof s?.expect === "object" && s.expect !== null && (s.timeoutMs === undefined || typeof s.timeoutMs === "number"));
    if (!ok) throw new Error(`step ${i + 1}: expected {"press"}, {"wait"} or {"expect"}, got ${JSON.stringify(step)}`);
    return s as Step;
  });
}

/** Returns a description of the first mismatch, or undefined when the deck matches. */
export function mismatch(deck: VirtualDeck, e: Expectation): string | undefined {
  const diff = (what: string, want: unknown, got: unknown) =>
    want === undefined || want === got ? undefined : `${what}: expected ${JSON.stringify(want)}, got ${JSON.stringify(got)}`;

  const checks = [
    diff("page", e.page, deck.currentPageId),
    diff("layout", e.layout, deck.layout?.layoutId),
    diff("revision", e.revision, deck.layout?.revision),
    diff("hidCount", e.hidCount, deck.hidLog.length),
    diff("hid", e.hid, deck.hidLog.at(-1)?.keyId),
  ];
  if (e.tile) {
    const t = e.tile;
    const page = t.page ?? deck.currentPageId;
    const view = deck.tile(page, t.key);
    if (!view) return `tile ${page}/${t.key}: not in the layout`;
    checks.push(
      diff(`tile ${t.key} label`, t.label, view.label),
      diff(`tile ${t.key} iconId`, t.iconId, view.iconId),
      diff(`tile ${t.key} bgColor`, t.bgColor, view.bgColor),
      diff(`tile ${t.key} valueText`, t.valueText, view.valueText),
      // progress travels as a 32-bit float
      diff(`tile ${t.key} progress`, t.progress === undefined ? undefined : Math.fround(t.progress), view.progress),
      diff(`tile ${t.key} on`, t.on, view.on),
    );
  }
  for (const [name, want] of Object.entries(e.settings ?? {})) {
    checks.push(diff(`settings.${name}`, want, deck.settings[name as keyof Settings]));
  }
  if (e.icon) {
    const icon = deck.icons.get(e.icon.id);
    if (!icon) return `icon ${e.icon.id}: not received`;
    checks.push(diff(`icon ${e.icon.id} size`, e.icon.size, icon.length));
  }
  return checks.find((c) => c !== undefined);
}

export const sleep = (ms: number) => new Promise<void>((resolve) => setTimeout(resolve, ms));

/** Polls until the deck matches, so expectations about messages still in flight work. */
export async function waitFor(deck: VirtualDeck, e: Expectation, timeoutMs = DEFAULT_EXPECT_TIMEOUT_MS): Promise<void> {
  const deadline = Date.now() + timeoutMs;
  for (;;) {
    const problem = mismatch(deck, e);
    if (!problem) return;
    if (Date.now() >= deadline) throw new Error(problem);
    await sleep(10);
  }
}

export interface ScriptResult {
  ok: boolean;
  failedStep?: number; // 1-based
  message?: string;
}

export async function runScript(deck: VirtualDeck, steps: Step[], log: (line: string) => void = () => {}): Promise<ScriptResult> {
  for (const [i, step] of steps.entries()) {
    log(`step ${i + 1}: ${JSON.stringify(step)}`);
    try {
      if ("press" in step) deck.press(step.press, { long: step.long });
      else if ("wait" in step) await sleep(step.wait);
      else await waitFor(deck, step.expect, step.timeoutMs);
    } catch (error) {
      return { ok: false, failedStep: i + 1, message: (error as Error).message };
    }
  }
  return { ok: true };
}
