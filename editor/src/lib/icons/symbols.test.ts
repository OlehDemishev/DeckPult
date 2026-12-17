import { expect, test } from "vitest";
import { repoText } from "../test-files";
import { SYMBOL_NAMES } from "./symbols";

test("the built-in symbols are exactly the deck's", () => {
  const c = repoText("firmware/src/ui/deck_ui.c");
  const names = [...c.matchAll(/\{"([a-z_]+)", LV_SYMBOL_[A-Z_0-9]+\}/g)].map((m) => m[1]);
  expect([...SYMBOL_NAMES].sort()).toEqual(names.sort());
});
