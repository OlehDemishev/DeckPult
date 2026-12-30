import { expect, test } from "vitest";
import { repoText } from "../test-files";
import { SYMBOL_NAMES, SYMBOLS } from "./symbols";

test("the built-in symbols are exactly the deck's", () => {
  const c = repoText("firmware/src/ui/deck_ui.c");
  const names = [...c.matchAll(/\{"([a-z_]+)", (?:LV_SYMBOL_[A-Z_0-9]+|"(?:\\x[0-9A-F]{2}){3}")\}/g)].map((m) => m[1]);
  expect([...SYMBOL_NAMES].sort()).toEqual(names.sort());
});

test("each symbol is a glyph the deck's icon font is made from", () => {
  const table = repoText("firmware/scripts/gen-fonts.sh");
  for (const c of Object.values(SYMBOLS)) expect(table).toContain(`0x${c.toString(16).toUpperCase()}=>`);
});
