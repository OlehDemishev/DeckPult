// Hues as CIE xy, for Matter lamps that take colours only that way.

// sRGB (D65) to CIE XYZ, for linear light.
const TO_XYZ = [
  [0.4124, 0.3576, 0.1805],
  [0.2126, 0.7152, 0.0722],
  [0.0193, 0.1192, 0.9505],
] as const;
const TO_RGB = [
  [3.2406, -1.5372, -0.4986],
  [-0.9689, 1.8758, 0.0415],
  [0.0557, -0.204, 1.057],
] as const;
const times = (m: ReadonlyArray<readonly [number, number, number]>, v: readonly number[]) => m.map((row) => row[0] * v[0]! + row[1] * v[1]! + row[2] * v[2]!);

/** The fully saturated colour of a hue (0–359). */
export function hueToXy(hue: number): [number, number] {
  const channel = (n: number) => {
    const k = (n + hue / 60) % 6;
    const c = 1 - Math.max(0, Math.min(k, 4 - k, 1));
    return c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4;
  };
  const [x, y, z] = times(TO_XYZ, [channel(5), channel(3), channel(1)]) as [number, number, number];
  return [x / (x + y + z), y / (x + y + z)];
}

export function xyToHue(x: number, y: number): number {
  if (y <= 0) return 0;
  const linear = times(TO_RGB, [x / y, 1, (1 - x - y) / y]).map((c) => Math.max(0, c));
  const top = Math.max(...linear);
  if (top === 0) return 0;
  const [r, g, b] = linear.map((c) => c / top).map((c) => (c <= 0.0031308 ? c * 12.92 : 1.055 * c ** (1 / 2.4) - 0.055)) as [number, number, number];
  const max = Math.max(r, g, b);
  const span = max - Math.min(r, g, b);
  if (span === 0) return 0;
  const sector = max === r ? ((g - b) / span + 6) % 6 : max === g ? (b - r) / span + 2 : (r - g) / span + 4;
  return Math.round(sector * 60) % 360;
}
