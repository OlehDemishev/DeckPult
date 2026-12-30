#!/usr/bin/env node
// Reads the deck's text fonts (firmware/src/ui/fonts/deck_font_<size>.c and the big digits, deck_num_<size>.c, made by lv_font_conv) and writes the numbers
// LVGL uses to measure text: line height, advance width per character and the kerning classes. The editor cuts tile
// labels with them at the same place as the deck (src/lib/geometry/text.ts). `--check` fails if the file is stale.
import { readFileSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const fontsDir = join(here, "../../firmware/src/ui/fonts");
const out = join(here, "../src/lib/geometry/font-metrics.json");
export const SIZES = [13, 16, 20, 28, 40, 80];

const numbers = (body) => body.split(/[\s,]+/).filter(Boolean).map((n) => Number.parseInt(n, n.startsWith("0x") ? 16 : 10));
function array(src, name) {
  const m = src.match(new RegExp(`${name}\\[\\]\\s*=\\s*\\{([^}]*)\\}`));
  if (!m) throw new Error(`${name} not found`);
  return numbers(m[1].replace(/\/\*[^*]*\*\//g, ""));
}
function field(src, name) {
  const m = src.match(new RegExp(`\\.${name}\\s*=\\s*(-?\\d+)`));
  if (!m) throw new Error(`.${name} not found`);
  return Number(m[1]);
}

/** One font: { lineHeight, glyphs: { codepoint: [advance in 1/16 px, left kern class, right kern class] }, ... } */
export function parseFont(src) {
  const advances = [...src.matchAll(/\{\.bitmap_index = \d+, \.adv_w = (\d+)/g)].map((m) => Number(m[1]));
  const left = array(src, "kern_left_class_mapping");
  const right = array(src, "kern_right_class_mapping");
  const cmapBlock = src.match(/cmaps\[\]\s*=\s*\{([\s\S]*?)\n\};/)[1];
  const glyphs = {};
  for (const m of cmapBlock.matchAll(/\.range_start = (\d+), \.range_length = (\d+), \.glyph_id_start = (\d+),\s*\.unicode_list = (\w+)/g)) {
    const [start, length, gidStart] = [Number(m[1]), Number(m[2]), Number(m[3])];
    const offsets = m[4] === "NULL" ? Array.from({ length }, (_, i) => i) : array(src, m[4]);
    offsets.forEach((ofs, i) => {
      const gid = gidStart + i;
      glyphs[start + ofs] = [advances[gid], left[gid] ?? 0, right[gid] ?? 0];
    });
  }
  return {
    lineHeight: field(src, "line_height"),
    kernScale: field(src, "kern_scale"),
    rightClasses: field(src, "right_class_cnt"),
    kern: array(src, "kern_class_values"),
    glyphs,
  };
}

export function build() {
  const fonts = {};
  for (const size of SIZES) fonts[size] = parseFont(readFileSync(join(fontsDir, `deck_${size < 40 ? "font" : "num"}_${size}.c`), "utf8"));
  return JSON.stringify(fonts) + "\n";
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const text = build();
  if (process.argv.includes("--check")) {
    if (readFileSync(out, "utf8") !== text) {
      console.error("font-metrics.json is out of date: run node scripts/gen-font-metrics.mjs");
      process.exit(1);
    }
  } else writeFileSync(out, text);
  console.log(`font metrics: sizes ${SIZES.join(", ")}`);
}
