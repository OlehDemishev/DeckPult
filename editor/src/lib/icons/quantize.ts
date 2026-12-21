// Turns RGBA pixels into at most 256 palette colours with alpha (docs/EDITOR.md, "Icons"). Pictures with few colours
// keep them exactly; others go through median cut and a few rounds of k-means, compared on premultiplied colour so
// that what is nearly transparent does not steal palette entries from what is visible.
import type { IndexedImage } from "./dpi";
import type { Rgba } from "./resize";

type Color = [number, number, number, number];

const key = (r: number, g: number, b: number, a: number) => ((r << 24) | (g << 16) | (b << 8) | a) >>> 0;

interface Entry {
  c: Color;
  /** premultiplied r, g, b and alpha, 0..255 */
  p: [number, number, number, number];
  n: number;
}

function premul(c: Color): [number, number, number, number] {
  const a = c[3] / 255;
  return [c[0] * a, c[1] * a, c[2] * a, c[3]];
}

function dist(a: readonly number[], b: readonly number[]): number {
  const d0 = a[0]! - b[0]!, d1 = a[1]! - b[1]!, d2 = a[2]! - b[2]!, d3 = a[3]! - b[3]!;
  return d0 * d0 * 0.3 + d1 * d1 * 0.59 + d2 * d2 * 0.11 + d3 * d3;
}

export function quantize(img: Rgba, maxColors = 256): IndexedImage {
  const count = img.width * img.height;
  const histogram = new Map<number, Entry>();
  const keys = new Uint32Array(count);
  for (let i = 0; i < count; i++) {
    let r = img.data[i * 4]!, g = img.data[i * 4 + 1]!, b = img.data[i * 4 + 2]!;
    const a = img.data[i * 4 + 3]!;
    if (a === 0) r = g = b = 0; // every invisible pixel is the same colour
    const k = key(r, g, b, a);
    keys[i] = k;
    const e = histogram.get(k);
    if (e) e.n++;
    else histogram.set(k, { c: [r, g, b, a], p: premul([r, g, b, a]), n: 1 });
  }
  const entries = [...histogram.values()];
  let palette: Color[];
  if (entries.length <= maxColors) palette = entries.map((e) => e.c);
  else palette = refine(entries, medianCut(entries, maxColors));

  // Map every distinct colour to its nearest palette entry once.
  const pp = palette.map(premul);
  const index = new Map<number, number>();
  for (const [k, e] of histogram) {
    let best = 0;
    let bestD = Infinity;
    for (let j = 0; j < pp.length; j++) {
      const d = dist(e.p, pp[j]!);
      if (d < bestD) (bestD = d), (best = j);
    }
    index.set(k, best);
  }
  const pixels = new Uint8Array(count);
  for (let i = 0; i < count; i++) pixels[i] = index.get(keys[i]!)!;
  return { width: img.width, height: img.height, palette, pixels };
}

function medianCut(entries: Entry[], maxColors: number): Color[] {
  let boxes: Entry[][] = [entries];
  while (boxes.length < maxColors) {
    // Split the box with the largest weighted spread along its widest channel.
    let bestBox = -1;
    let bestScore = 0;
    let bestChannel = 0;
    boxes.forEach((box, i) => {
      if (box.length < 2) return;
      for (let ch = 0; ch < 4; ch++) {
        let lo = Infinity, hi = -Infinity, n = 0;
        for (const e of box) {
          lo = Math.min(lo, e.p[ch]!);
          hi = Math.max(hi, e.p[ch]!);
          n += e.n;
        }
        const score = (hi - lo) * Math.sqrt(n);
        if (score > bestScore) (bestScore = score), (bestBox = i), (bestChannel = ch);
      }
    });
    if (bestBox < 0) break;
    const box = boxes[bestBox]!.slice().sort((a, b) => a.p[bestChannel]! - b.p[bestChannel]!);
    const total = box.reduce((s, e) => s + e.n, 0);
    let acc = 0;
    let cut = 1;
    for (let i = 0; i < box.length - 1; i++) {
      acc += box[i]!.n;
      if (acc >= total / 2) {
        cut = i + 1;
        break;
      }
      cut = i + 1;
    }
    boxes = [...boxes.slice(0, bestBox), box.slice(0, cut), box.slice(cut), ...boxes.slice(bestBox + 1)];
  }
  return boxes.map(average);
}

function average(box: Entry[]): Color {
  let r = 0, g = 0, b = 0, a = 0, n = 0;
  for (const e of box) {
    r += e.p[0] * e.n;
    g += e.p[1] * e.n;
    b += e.p[2] * e.n;
    a += e.p[3] * e.n;
    n += e.n;
  }
  if (!n || a === 0) return [0, 0, 0, 0];
  const alpha = a / n;
  const k = 255 / alpha;
  return [clamp((r / n) * k), clamp((g / n) * k), clamp((b / n) * k), clamp(alpha)];
}

const clamp = (v: number) => Math.max(0, Math.min(255, Math.round(v)));

function refine(entries: Entry[], palette: Color[], rounds = 4): Color[] {
  let pal = palette;
  for (let round = 0; round < rounds; round++) {
    const pp = pal.map(premul);
    const groups: Entry[][] = pal.map(() => []);
    for (const e of entries) {
      let best = 0;
      let bestD = Infinity;
      for (let j = 0; j < pp.length; j++) {
        const d = dist(e.p, pp[j]!);
        if (d < bestD) (bestD = d), (best = j);
      }
      groups[best]!.push(e);
    }
    pal = groups.map((g, i) => (g.length ? average(g) : pal[i]!));
  }
  // Fully transparent pixels must stay fully transparent.
  if (entries.some((e) => e.c[3] === 0) && !pal.some((c) => c[3] === 0)) pal[pal.length - 1] = [0, 0, 0, 0];
  return pal;
}
