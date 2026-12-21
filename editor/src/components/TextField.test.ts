// @vitest-environment happy-dom
import { flushSync, mount, unmount } from "svelte";
import { afterEach, expect, test } from "vitest";
import type { Editor } from "../lib/store/editor.svelte";
import TextField from "./TextField.svelte";

let app: Record<string, unknown> | undefined;
afterEach(() => {
  if (app) void unmount(app);
  app = undefined;
  document.body.innerHTML = "";
});

function field(props: { max?: number; autofocus?: boolean; oninput?: (v: string) => void; oncommit?: (v: string) => void }) {
  const ed = { t: (key: string) => key } as unknown as Editor;
  app = mount(TextField, { target: document.body, props: { ed, label: "Label", value: "Old", max: 10, ...props } });
  flushSync();
  return document.querySelector("input")!;
}

function type(input: HTMLInputElement, text: string) {
  input.value = text;
  input.dispatchEvent(new Event("input", { bubbles: true }));
  flushSync();
}

test("typed text is passed on and stays in the field", () => {
  const passed: string[] = [];
  const input = field({ oninput: (v) => passed.push(v) });
  input.focus();
  type(input, "New");
  expect(passed).toEqual(["New"]);
  expect(input.value).toBe("New");
});

test("typed text is committed when the field is left", () => {
  const committed: string[] = [];
  const input = field({ oncommit: (v) => committed.push(v) });
  input.focus();
  type(input, "New");
  input.blur();
  expect(committed).toEqual(["New"]);
});

test("text over the limit stays while typing, is not passed on and goes when the field is left", () => {
  const passed: string[] = [];
  const input = field({ max: 4, oninput: (v) => passed.push(v), oncommit: (v) => passed.push(v) });
  input.focus();
  type(input, "Longer");
  expect(input.value).toBe("Longer");
  input.blur();
  flushSync();
  expect(input.value).toBe("Old");
  expect(passed).toEqual([]);
});

test("a field that opens for renaming has its old text selected", () => {
  const input = field({ autofocus: true });
  expect(document.activeElement).toBe(input);
  expect([input.selectionStart, input.selectionEnd]).toEqual([0, 3]);
});
