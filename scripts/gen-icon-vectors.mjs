#!/usr/bin/env node
// Writes the golden icon files in tests/icons (format: docs/EDITOR.md, "Icons"). `--check` fails if they differ.
//   tests/icons/good/<icon_id>.dpi            must be accepted under that id
//   tests/icons/bad/<icon_id>.<reason>.dpi    must be refused; the id fits the content except for reason "wrong_id"
import { createHash } from "node:crypto";
import { existsSync, mkdirSync, readdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "../tests/icons");
const id = (file) => "i-" + createHash("sha256").update(file).digest("hex").slice(0, 20);

/** `palette`: [r, g, b, a] entries; `pixel(x, y)`: palette index. */
function icon(width, height, palette, pixel, { magic = "DPI1", colors = palette.length, reserved = 0 } = {}) {
  const head = Buffer.alloc(12);
  head.write(magic, "latin1");
  head.writeUInt16LE(width, 4);
  head.writeUInt16LE(height, 6);
  head.writeUInt16LE(colors, 8);
  head.writeUInt16LE(reserved, 10);
  const pixels = Buffer.alloc(width * height, 0);
  for (let y = 0; y < height; y++) for (let x = 0; x < width; x++) pixels[y * width + x] = pixel(x, y);
  return Buffer.concat([head, Buffer.from(palette.flatMap(([r, g, b, a]) => [b, g, r, a])), pixels]);
}

const clear = [0, 0, 0, 0];
const quarters = [clear, [255, 0, 0, 255], [0, 255, 0, 255], [0, 0, 255, 255], [255, 255, 255, 128]];
const quarter = (n) => (x, y) => 1 + (x >= n / 2 ? 1 : 0) + (y >= n / 2 ? 2 : 0);
// A disc with a soft edge and a left-to-right colour ramp: 256 colours, so every palette entry counts.
const ramp = [clear, ...Array.from({ length: 255 }, (_, i) => [i + 1, 255 - i, 128, i % 5 === 4 ? 160 : 255])];
const disc = (n) => (x, y) => (Math.hypot(x - n / 2 + 0.5, y - n / 2 + 0.5) < n / 2 ? 1 + Math.floor((x * 254) / (n - 1)) : 0);

const good = [
  icon(1, 1, [[18, 52, 86, 255]], () => 0),
  icon(32, 32, quarters, quarter(32)),
  icon(48, 24, quarters, (x, y) => (x + y) % 5),
  icon(80, 80, ramp, disc(80)),
  icon(128, 128, ramp, disc(128)),
];
const base = good[1];
const bad = {
  magic: icon(32, 32, quarters, quarter(32), { magic: "DPI2" }),
  zero_width: icon(0, 32, quarters, () => 0),
  too_wide: icon(129, 1, quarters, () => 0),
  too_high: icon(1, 129, quarters, () => 0),
  no_colors: icon(4, 4, [], () => 0),
  too_many_colors: icon(4, 4, Array.from({ length: 257 }, () => clear), () => 0),
  reserved: icon(4, 4, quarters, () => 0, { reserved: 1 }),
  index_out_of_palette: icon(4, 4, quarters, (x, y) => (x === 3 && y === 3 ? 5 : 0)),
  too_short: base.subarray(0, base.length - 1),
  too_long: Buffer.concat([base, Buffer.from([0])]),
  only_header: base.subarray(0, 12),
  cut_header: base.subarray(0, 11),
};

const files = new Map();
for (const file of good) files.set(`good/${id(file)}.dpi`, file);
for (const [reason, file] of Object.entries(bad)) files.set(`bad/${id(file)}.${reason}.dpi`, file);
files.set("bad/i-0123456789abcdef0123.wrong_id.dpi", base);

const check = process.argv.includes("--check");
const present = ["good", "bad"].flatMap((d) => (existsSync(join(root, d)) ? readdirSync(join(root, d)).map((f) => `${d}/${f}`) : []));
const differing = [...files].filter(([name, file]) => !existsSync(join(root, name)) || !readFileSync(join(root, name)).equals(file));
const stale = present.filter((name) => !files.has(name));
if (check) {
  if (differing.length || stale.length) {
    console.error("tests/icons is out of date, run scripts/gen-icon-vectors.mjs:", [...differing.map(([n]) => n), ...stale].join(", "));
    process.exit(1);
  }
} else {
  for (const d of ["good", "bad"]) mkdirSync(join(root, d), { recursive: true });
  for (const name of stale) rmSync(join(root, name));
  for (const [name, file] of differing) writeFileSync(join(root, name), file);
}
console.log(`icons: ${good.length} good, ${files.size - good.length} bad`);
