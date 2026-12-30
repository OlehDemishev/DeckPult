// The preview's colours against the firmware's own (firmware/src/ui/deck_theme.c).
import { describe, expect, test } from "vitest";
import { repoFile } from "../test-files";
import { DARK, LIGHT, TEXT_DARK, TEXT_LIGHT, themeOf, tileColors } from "./colors";

const source = new TextDecoder().decode(new Uint8Array(repoFile("firmware/src/ui/deck_theme.c")));

describe.each([["k_dark", DARK], ["k_light", LIGHT]] as const)("%s", (name, theme) => {
  const body = source.split(`${name} = {`)[1]!.split("};")[0]!;
  test.each([["bg", "bg"], ["tile", "tile"], ["tint_base", "tintBase"], ["text", "text"], ["muted", "muted"], ["caption", "caption"], ["dot", "dot"], ["red", "red"]] as const)(
    "%s",
    (field, key) => {
      expect(theme[key]).toBe(Number.parseInt(new RegExp(`\\.${field} = 0x([0-9A-F]{6})`).exec(body)![1]!, 16));
    },
  );
});

test("an app that does not say means dark", () => {
  expect(themeOf(undefined)).toBe(DARK);
  expect(themeOf(true)).toBe(LIGHT);
});

test("light: a pale tint, black text and an icon dark enough to see", () => {
  const yellow = tileColors(0xffd60a, 0, false, false, LIGHT);
  expect(yellow).toMatchObject({ bg: 0xfff6ce, text: 0x000000 });
  const [r, g, b] = [yellow.accent >> 16, (yellow.accent >> 8) & 0xff, yellow.accent & 0xff];
  expect((r! * 299 + g! * 587 + b! * 114) / 1000).toBeLessThan(151);
  expect(tileColors(undefined, 0, false, true, LIGHT).bg).toBe(0xffffff);
});

test("a tile that is on has the same colours in both themes", () => {
  expect(tileColors(0xffd60a, 0, true, false, LIGHT)).toEqual(tileColors(0xffd60a, 0, true, false, DARK));
  expect(tileColors(0xffd60a, 0, true, false, LIGHT).text).toBe(TEXT_DARK);
  expect(tileColors(0x2b5797, 0, true, false, LIGHT).text).toBe(TEXT_LIGHT);
});
