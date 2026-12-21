import { afterEach, beforeEach, expect, test, vi } from "vitest";
import { Saver } from "./saver";

beforeEach(() => vi.useFakeTimers());
afterEach(() => vi.useRealTimers());

function setup(fail = () => false) {
  const calls: string[] = [];
  const done: string[] = [];
  let release: (() => void) | null = null;
  const saver = new Saver<string>({
    save: (doc) =>
      new Promise((resolve, reject) => {
        calls.push(doc);
        release = () => (fail() ? reject(new Error("x")) : resolve(doc));
      }),
    saved: (stored) => done.push(stored),
    failed: () => done.push("failed"),
  });
  return { saver, calls, done, release: () => release?.() };
}

test("saves 500 ms after the last change", async () => {
  const { saver, calls } = setup();
  saver.changed("a");
  vi.advanceTimersByTime(300);
  saver.changed("b");
  vi.advanceTimersByTime(499);
  expect(calls).toEqual([]);
  vi.advanceTimersByTime(1);
  expect(calls).toEqual(["b"]);
});

test("a change during a save is saved after it, never lost", async () => {
  const { saver, calls, done, release } = setup();
  saver.changed("a");
  vi.advanceTimersByTime(500);
  saver.changed("b");
  vi.advanceTimersByTime(500);
  expect(calls).toEqual(["a"]);
  release();
  await vi.waitFor(() => expect(calls).toEqual(["a", "b"]));
  release();
  await vi.waitFor(() => expect(done).toEqual(["a", "b"]));
  expect(saver.dirty).toBe(false);
});

test("flush saves at once and waits; a failed save is kept for the next try", async () => {
  let failing = true;
  const { saver, calls, done, release } = setup(() => failing);
  saver.changed("a");
  const f = saver.flush();
  release();
  expect(await f).toBe(false);
  expect(done).toEqual(["failed"]);
  failing = false;
  const g = saver.flush();
  await vi.waitFor(() => expect(calls).toEqual(["a", "a"]));
  release();
  expect(await g).toBe(true);
});

test("drop forgets what is pending", () => {
  const { saver, calls } = setup();
  saver.changed("a");
  saver.drop();
  vi.advanceTimersByTime(1000);
  expect(calls).toEqual([]);
});
