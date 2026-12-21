// Turns a picture into a deck icon: decode (SVG only ever through an <img>, never put into the page), trim the empty
// border, fit into the screen class's square, downscale by area, quantise to 256 colours with alpha, encode DPI1.
import { type IndexedImage, encodeIcon } from "./dpi";
import { quantize } from "./quantize";
import { type Rgba, downscale, fitSize } from "./resize";

export const ACCEPT_ATTR = ".png,.jpg,.jpeg,.webp,.svg,image/png,image/jpeg,image/webp,image/svg+xml";
const ACCEPTED_TYPES = ["image/png", "image/jpeg", "image/webp", "image/svg+xml"];
const MAX_SOURCE = 1024;

export interface ConvertedIcon {
  file: Uint8Array;
  image: IndexedImage;
  previewUrl: string;
}

export function isSvg(file: { type: string; name?: string }): boolean {
  return file.type === "image/svg+xml" || /\.svg$/i.test(file.name ?? "");
}

export function isAccepted(file: { type: string; name?: string }): boolean {
  return ACCEPTED_TYPES.includes(file.type) || /\.(png|jpe?g|webp|svg)$/i.test(file.name ?? "");
}

function context(w: number, h: number): CanvasRenderingContext2D {
  const c = document.createElement("canvas");
  c.width = w;
  c.height = h;
  const ctx = c.getContext("2d", { willReadFrequently: true });
  if (!ctx) throw new Error("no canvas");
  return ctx;
}

function loadImage(url: string): Promise<HTMLImageElement> {
  return new Promise((resolve, reject) => {
    const img = new Image();
    img.onload = () => resolve(img);
    img.onerror = () => reject(new Error("decode"));
    img.src = url;
  });
}

/** Draws an SVG through an image element (its scripts and links never run) into a `box` square, keeping its shape. */
async function rasterSvg(svgText: string, box: number): Promise<Rgba> {
  const url = URL.createObjectURL(new Blob([svgText], { type: "image/svg+xml" }));
  try {
    const img = await loadImage(url);
    const w = img.naturalWidth || box;
    const h = img.naturalHeight || box;
    const k = box / Math.max(w, h);
    const dw = Math.max(1, Math.round(w * k));
    const dh = Math.max(1, Math.round(h * k));
    const ss = 4; // draw large, then downscale by area for clean edges
    const ctx = context(dw * ss, dh * ss);
    ctx.drawImage(img, 0, 0, dw * ss, dh * ss);
    const big = ctx.getImageData(0, 0, dw * ss, dh * ss);
    return downscale({ width: big.width, height: big.height, data: big.data }, dw, dh);
  } finally {
    URL.revokeObjectURL(url);
  }
}

async function rasterBitmap(blob: Blob): Promise<Rgba> {
  const bitmap = await createImageBitmap(blob);
  try {
    const k = Math.min(1, MAX_SOURCE / Math.max(bitmap.width, bitmap.height));
    const w = Math.max(1, Math.round(bitmap.width * k));
    const h = Math.max(1, Math.round(bitmap.height * k));
    const ctx = context(w, h);
    ctx.imageSmoothingQuality = "high";
    ctx.drawImage(bitmap, 0, 0, w, h);
    return { width: w, height: h, data: ctx.getImageData(0, 0, w, h).data };
  } finally {
    bitmap.close();
  }
}

/** Cuts away fully transparent rows and columns around the picture. */
export function trim(img: Rgba): Rgba {
  const alpha = (x: number, y: number) => img.data[(y * img.width + x) * 4 + 3]!;
  let top = 0;
  let bottom = img.height - 1;
  const rowEmpty = (y: number) => {
    for (let x = 0; x < img.width; x++) if (alpha(x, y) > 0) return false;
    return true;
  };
  while (top < bottom && rowEmpty(top)) top++;
  while (bottom > top && rowEmpty(bottom)) bottom--;
  let left = 0;
  let right = img.width - 1;
  const colEmpty = (x: number) => {
    for (let y = top; y <= bottom; y++) if (alpha(x, y) > 0) return false;
    return true;
  };
  while (left < right && colEmpty(left)) left++;
  while (right > left && colEmpty(right)) right--;
  if (top === 0 && left === 0 && bottom === img.height - 1 && right === img.width - 1) return img;
  const w = right - left + 1;
  const h = bottom - top + 1;
  const data = new Uint8ClampedArray(w * h * 4);
  for (let y = 0; y < h; y++)
    data.set(img.data.subarray(((top + y) * img.width + left) * 4, ((top + y) * img.width + right + 1) * 4), y * w * 4);
  return { width: w, height: h, data };
}

/** The pure part: RGBA pixels -> icon file that fits a `box` square (never larger than the picture). */
export function rgbaToIcon(source: Rgba, box: number): { file: Uint8Array; image: IndexedImage } {
  const trimmed = trim(source);
  const { width, height } = fitSize(trimmed.width, trimmed.height, box);
  const image = quantize(downscale(trimmed, width, height));
  return { file: encodeIcon(image), image };
}

export function previewUrl(image: IndexedImage): string {
  const ctx = context(image.width, image.height);
  const data = ctx.createImageData(image.width, image.height);
  image.pixels.forEach((p, i) => data.data.set(image.palette[p] ?? [0, 0, 0, 0], i * 4));
  ctx.putImageData(data, 0, 0);
  return ctx.canvas.toDataURL("image/png");
}

export async function convertFile(file: File, box: number): Promise<ConvertedIcon> {
  const rgba = isSvg(file) ? await rasterSvg(await file.text(), box) : await rasterBitmap(file);
  const { file: bytes, image } = rgbaToIcon(rgba, box);
  return { file: bytes, image, previewUrl: previewUrl(image) };
}

/** A library icon: an SVG the editor builds itself from Lucide's path data, in one colour. */
export async function convertSvgText(svg: string, box: number): Promise<ConvertedIcon> {
  const { file: bytes, image } = rgbaToIcon(await rasterSvg(svg, box), box);
  return { file: bytes, image, previewUrl: previewUrl(image) };
}
