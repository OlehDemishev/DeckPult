// Test helper: reads repository files (tests/...) in vitest, which runs on Node. Not part of the app bundle.
// @ts-expect-error -- Node's types are not installed; only the tests use this.
import { readFileSync, readdirSync } from "node:fs";

const ROOT = new URL("../../../", import.meta.url);

export function repoFile(path: string): Uint8Array {
  return new Uint8Array((readFileSync as (p: URL) => Uint8Array)(new URL(path, ROOT)));
}

export function repoText(path: string): string {
  return new TextDecoder().decode(repoFile(path));
}

export function repoDir(path: string): string[] {
  return ((readdirSync as (p: URL) => string[])(new URL(path, ROOT))).sort();
}
