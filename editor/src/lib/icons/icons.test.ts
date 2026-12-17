import { describe, expect, test } from "vitest";
import { repoDir, repoFile } from "../test-files";
import { rgbaToIcon, trim } from "./convert";
import { decodeIcon, encodeIcon, fromBase64, iconIdOf, toBase64, toRgba } from "./dpi";
import { iconSvg, search } from "./lucide";
import { quantize } from "./quantize";
import { downscale, fitSize } from "./resize";
import { hex, sha256 } from "./sha256";

const enc = (s: string) => new TextEncoder().encode(s);

describe("sha256", () => {
  test.each([
    ["", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"],
    ["abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"],
    ["abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"],
  ])("%j", (text, digest) => expect(hex(sha256(enc(text)))).toBe(digest));

  test("a million a's", () => {
    expect(hex(sha256(new Uint8Array(1_000_000).fill(0x61)))).toBe("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
  });
});

describe("DPI1 golden files (tests/icons)", () => {
  const good = repoDir("tests/icons/good");
  const bad = repoDir("tests/icons/bad");

  test("are there", () => {
    expect(good.length).toBeGreaterThan(0);
    expect(bad.length).toBeGreaterThan(0);
  });

  test.each(good)("good %s decodes, re-encodes byte for byte and has its id", (name) => {
    const file = repoFile(`tests/icons/good/${name}`);
    const img = decodeIcon(file);
    expect(typeof img).toBe("object");
    if (typeof img === "string") return;
    expect(Array.from(encodeIcon(img))).toEqual(Array.from(file));
    expect(iconIdOf(file)).toBe(name.replace(/\.dpi$/, ""));
    expect(toRgba(img).length).toBe(img.width * img.height * 4);
  });

  test.each(bad)("bad %s is refused", (name) => {
    const file = repoFile(`tests/icons/bad/${name}`);
    const wrongId = name.includes("wrong_id");
    if (wrongId) expect(iconIdOf(file)).not.toBe(name.split(".")[0]);
    else expect(typeof decodeIcon(file)).toBe("string");
  });
});

test("base64 round trip", () => {
  const bytes = new Uint8Array(300).map((_, i) => (i * 37) & 255);
  expect(Array.from(fromBase64(toBase64(bytes)))).toEqual(Array.from(bytes));
});

function solid(w: number, h: number, rgba: [number, number, number, number]) {
  const data = new Uint8ClampedArray(w * h * 4);
  for (let i = 0; i < w * h; i++) data.set(rgba, i * 4);
  return { width: w, height: h, data };
}

describe("resize", () => {
  test("fits into the square, never grows", () => {
    expect(fitSize(200, 100, 48)).toEqual({ width: 48, height: 24 });
    expect(fitSize(20, 10, 48)).toEqual({ width: 20, height: 10 });
    expect(fitSize(1, 1000, 32)).toEqual({ width: 1, height: 32 });
  });
  test("downscale keeps a solid colour and averages transparency", () => {
    const out = downscale(solid(10, 10, [200, 100, 50, 255]), 3, 3);
    expect(Array.from(out.data.slice(0, 4))).toEqual([200, 100, 50, 255]);
    const half = solid(2, 1, [255, 0, 0, 255]);
    half.data.set([0, 0, 0, 0], 4);
    const one = downscale(half, 1, 1);
    expect(Array.from(one.data)).toEqual([255, 0, 0, 128]);
  });
});

describe("quantize", () => {
  test("few colours are kept exactly", () => {
    const img = solid(4, 4, [10, 20, 30, 255]);
    img.data.set([0, 0, 0, 0], 0);
    const q = quantize(img);
    expect(q.palette.length).toBe(2);
    expect(q.palette).toContainEqual([10, 20, 30, 255]);
  });
  test("many colours become at most 256, close to the source", () => {
    const w = 64;
    const data = new Uint8ClampedArray(w * w * 4);
    for (let y = 0; y < w; y++)
      for (let x = 0; x < w; x++) data.set([x * 4, y * 4, (x + y) * 2, 255], (y * w + x) * 4);
    const q = quantize({ width: w, height: w, data });
    expect(q.palette.length).toBeLessThanOrEqual(256);
    let err = 0;
    for (let i = 0; i < w * w; i++) {
      const c = q.palette[q.pixels[i]!]!;
      err += Math.abs(c[0] - data[i * 4]!) + Math.abs(c[1] - data[i * 4 + 1]!) + Math.abs(c[2] - data[i * 4 + 2]!);
    }
    expect(err / (w * w)).toBeLessThan(12);
  });
});

describe("picture to icon", () => {
  test("trims the empty border and fits the screen class", () => {
    const img = solid(100, 60, [0, 0, 0, 0]);
    for (let y = 10; y < 50; y++) for (let x = 20; x < 80; x++) img.data.set([255, 200, 0, 255], (y * 100 + x) * 4);
    expect(trim(img)).toMatchObject({ width: 60, height: 40 });
    const { file, image } = rgbaToIcon(img, 48);
    expect(image.width).toBe(48);
    expect(image.height).toBe(32);
    expect(typeof decodeIcon(file)).toBe("object");
  });
});

describe("library", () => {
  const lib = {
    names: ["rocket", "house", "settings"],
    nodes: { rocket: [["path", { d: "M1 1", key: "a" }]], house: [["script", {}], ["circle", { cx: "1", onload: "x" }]], settings: [] },
    tags: { settings: ["cog", "gear"], house: ["home"] },
  } as never;
  test("search by name, then tag", () => {
    expect(search(lib, "ro")).toEqual(["rocket"]);
    expect(search(lib, "gear")).toEqual(["settings"]);
    expect(search(lib, "")).toHaveLength(3);
  });
  test("svg keeps only drawing elements and plain attributes", () => {
    const svg = iconSvg((lib as { nodes: Record<string, never> }).nodes.house!, "#ffffff");
    expect(svg).not.toContain("script");
    expect(svg).toContain("<circle");
    expect(svg).not.toContain("key=");
    expect(svg).not.toContain("onload");
    expect(iconSvg([["path", { d: '"/><script>' }]] as never, "#000")).not.toContain("<script>");
  });
});
