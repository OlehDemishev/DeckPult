// Downscaling by area averaging on premultiplied colour: every source pixel counts by the share of the target pixel it
// covers, so thin lines fade instead of vanishing and transparent edges get no dark fringe.

export interface Rgba {
  width: number;
  height: number;
  data: Uint8ClampedArray;
}

/** Size that fits `w x h` into a `box` square, keeping the aspect ratio; never larger than the original. */
export function fitSize(w: number, h: number, box: number): { width: number; height: number } {
  const scale = Math.min(1, box / Math.max(w, h));
  return { width: Math.max(1, Math.round(w * scale)), height: Math.max(1, Math.round(h * scale)) };
}

function resample(src: Float64Array, sw: number, sh: number, dw: number, horizontal: boolean): Float64Array {
  // One pass along x (horizontal) or y; `src` has 4 premultiplied channels per pixel.
  const len = horizontal ? sw : sh;
  const other = horizontal ? sh : sw;
  const out = new Float64Array((horizontal ? dw * sh : sw * dw) * 4);
  const scale = len / dw;
  for (let o = 0; o < other; o++) {
    for (let d = 0; d < dw; d++) {
      const start = d * scale;
      const end = start + scale;
      let acc0 = 0, acc1 = 0, acc2 = 0, acc3 = 0;
      for (let s = Math.floor(start); s < Math.min(len, Math.ceil(end)); s++) {
        const weight = Math.min(end, s + 1) - Math.max(start, s);
        if (weight <= 0) continue;
        const i = (horizontal ? o * sw + s : s * sw + o) * 4;
        acc0 += src[i]! * weight;
        acc1 += src[i + 1]! * weight;
        acc2 += src[i + 2]! * weight;
        acc3 += src[i + 3]! * weight;
      }
      const j = (horizontal ? o * dw + d : d * sw + o) * 4;
      out[j] = acc0 / scale;
      out[j + 1] = acc1 / scale;
      out[j + 2] = acc2 / scale;
      out[j + 3] = acc3 / scale;
    }
  }
  return out;
}

export function downscale(img: Rgba, width: number, height: number): Rgba {
  if (width === img.width && height === img.height) return { width, height, data: new Uint8ClampedArray(img.data) };
  const pre = new Float64Array(img.width * img.height * 4);
  for (let i = 0; i < pre.length; i += 4) {
    const a = img.data[i + 3]! / 255;
    pre[i] = img.data[i]! * a;
    pre[i + 1] = img.data[i + 1]! * a;
    pre[i + 2] = img.data[i + 2]! * a;
    pre[i + 3] = img.data[i + 3]!;
  }
  const h = resample(pre, img.width, img.height, width, true);
  const v = resample(h, width, img.height, height, false);
  const data = new Uint8ClampedArray(width * height * 4);
  for (let i = 0; i < data.length; i += 4) {
    const a = v[i + 3]!;
    const k = a > 0 ? 255 / a : 0;
    data[i] = Math.round(v[i]! * k);
    data[i + 1] = Math.round(v[i + 1]! * k);
    data[i + 2] = Math.round(v[i + 2]! * k);
    data[i + 3] = Math.round(a);
  }
  return { width, height, data };
}
