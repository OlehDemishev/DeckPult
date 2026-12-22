// What a Tuya lamp can do and how it says so. There are two families of data points: 20–24 in newer lamps, 1–5 in older
// ones and in sockets. Which one a lamp has is seen from the state it reports, never assumed from its model.
import type { Dps } from "./tuya-protocol.js";

interface Family {
  power: string;
  mode?: string;
  brightness?: string;
  white?: string;
  colour?: string;
  timer?: string;
  min: number;
  max: number;
  /** Lowest value of the white scale is 0; colours as hhhhssssvvvv (else rrggbbhhhhssvv). */
  wide: boolean;
}

export interface LampState {
  on: boolean;
  /** 1–100. Missing: the lamp cannot dim. */
  percent?: number;
  /** 0 (warm) – 100 (cold). Missing: only one white. */
  white?: number;
  /** Missing: no colours. */
  colour?: { hue: number; saturation: number };
  /** Shows a colour now, not white. */
  coloured: boolean;
  /** Seconds until the lamp switches itself off, 0 without a timer. Missing: it has no timer. */
  timer?: number;
}

const clamp = (n: number, min: number, max: number) => Math.max(min, Math.min(max, Math.round(n)));

function familyOf(dps: Dps): Family | null {
  const has = (k: string) => (dps[k] === undefined || dps[k] === null ? undefined : k);
  if (typeof dps["20"] === "boolean") {
    return { power: "20", mode: has("21"), brightness: has("22"), white: has("23"), colour: has("24"), timer: typeof dps["26"] === "number" ? "26" : undefined, min: 10, max: 1000, wide: true };
  }
  if (typeof dps["1"] !== "boolean") return null;
  if (typeof dps["2"] === "number") return { power: "1", brightness: "2", min: 25, max: 255, wide: false }; // A plain dimmer.
  if (typeof dps["2"] === "string" && typeof dps["3"] === "number") {
    return { power: "1", mode: "2", brightness: "3", white: has("4"), colour: has("5"), min: 25, max: 255, wide: false };
  }
  return { power: "1", min: 0, max: 0, wide: false }; // A socket or switch.
}

export class Lamp {
  private readonly dps: Dps = {};
  /** When the lamp last told what is left of its timer. */
  private timerAt = 0;

  /** Takes a full or partial report. */
  report(dps: Dps): void {
    Object.assign(this.dps, dps);
    if ("26" in dps) this.timerAt = Date.now();
  }

  get state(): LampState | null {
    const f = familyOf(this.dps);
    if (!f) return null;
    const coloured = f.mode !== undefined && this.dps[f.mode] === "colour" && f.colour !== undefined;
    const colour = f.colour ? this.readColour(f) : undefined;
    const raw = coloured ? (colour!.value / 100) * f.max : Number(f.brightness ? this.dps[f.brightness] : NaN);
    return {
      on: this.dps[f.power] === true,
      ...(Number.isFinite(raw) ? { percent: coloured ? clamp(colour!.value, 1, 100) : clamp(1 + ((raw - f.min) / (f.max - f.min)) * 99, 1, 100) } : {}),
      ...(f.white ? { white: clamp((Number(this.dps[f.white]) / f.max) * 100, 0, 100) } : {}),
      ...(colour ? { colour: { hue: colour.hue, saturation: colour.saturation } } : {}),
      coloured,
      ...(f.timer ? { timer: this.timerLeft(f.timer) } : {}),
    };
  }

  power(on: boolean): Dps {
    return { [familyOf(this.dps)?.power ?? "20"]: on };
  }

  /** Also switches the lamp on. Null: it cannot do that. */
  brightness(percent: number): Dps | null {
    const f = familyOf(this.dps);
    const state = this.state;
    if (!f?.brightness || !state) return null;
    const value = clamp(percent, 1, 100);
    if (state.coloured) return { [f.power]: true, [f.colour!]: writeColour(f, state.colour!.hue, state.colour!.saturation, value) };
    return { [f.power]: true, [f.brightness]: clamp(f.min + ((value - 1) / 99) * (f.max - f.min), f.min, f.max) };
  }

  white(white: number, percent?: number): Dps | null {
    const f = familyOf(this.dps);
    if (!f?.white) return null;
    return {
      [f.power]: true,
      ...(f.mode ? { [f.mode]: "white" } : {}),
      [f.white]: clamp((white / 100) * f.max, 0, f.max),
      ...(percent === undefined || !f.brightness ? {} : { [f.brightness]: clamp(f.min + ((clamp(percent, 1, 100) - 1) / 99) * (f.max - f.min), f.min, f.max) }),
    };
  }

  colour(hue: number, saturation = 100, percent?: number): Dps | null {
    const f = familyOf(this.dps);
    if (!f?.colour) return null;
    return {
      [f.power]: true,
      ...(f.mode ? { [f.mode]: "colour" } : {}),
      [f.colour]: writeColour(f, hue, saturation, clamp(percent ?? this.state?.percent ?? 100, 1, 100)),
    };
  }

  /**
   * Seconds until off; 0 ends the timer. The lamp counts by itself, so it needs no computer. Its countdown flips the
   * switch: for a lamp that is off it would mean on, so the lamp goes on with it.
   */
  timer(seconds: number): Dps | null {
    const f = familyOf(this.dps);
    if (!f?.timer) return null;
    return { ...(seconds > 0 ? { [f.power]: true } : {}), [f.timer]: clamp(seconds, 0, 86_400) };
  }

  private timerLeft(id: string): number {
    const familyPower = familyOf(this.dps)!.power;
    const told = Number(this.dps[id]);
    if (told <= 0 || this.dps[familyPower] !== true) return 0;
    return Math.max(0, Math.round(told - (Date.now() - this.timerAt) / 1000));
  }

  private readColour(f: Family): { hue: number; saturation: number; value: number } {
    const hex = String(this.dps[f.colour!]);
    const at = (from: number, to: number) => parseInt(hex.slice(from, to), 16) || 0;
    return f.wide
      ? { hue: at(0, 4) % 360, saturation: clamp(at(4, 8) / 10, 0, 100), value: clamp(at(8, 12) / 10, 0, 100) }
      : { hue: at(6, 10) % 360, saturation: clamp(at(10, 12) / 2.55, 0, 100), value: clamp(at(12, 14) / 2.55, 0, 100) };
  }
}

function writeColour(f: Family, hue: number, saturation: number, value: number): string {
  const h = ((Math.round(hue) % 360) + 360) % 360;
  const hex = (n: number, width: number) => Math.round(n).toString(16).padStart(width, "0");
  if (f.wide) return hex(h, 4) + hex(saturation * 10, 4) + hex(value * 10, 4);
  return hex(rgb(h, saturation, value), 6) + hex(h, 4) + hex(saturation * 2.55, 2) + hex(value * 2.55, 2);
}

/** 0xRRGGBB. */
export function rgb(hue: number, saturation: number, value: number): number {
  const channel = (n: number) => {
    const k = (n + hue / 60) % 6;
    return Math.round(255 * (value / 100) * (1 - (saturation / 100) * Math.max(0, Math.min(k, 4 - k, 1))));
  };
  return channel(5) * 65536 + channel(3) * 256 + channel(1);
}

/** A white tone as it looks, for the tile that sets it: 0 warm, 100 cold. Light, so its text is dark. */
export function whiteColour(white: number): number {
  const mix = (warm: number, cool: number) => Math.round(warm + ((cool - warm) * white) / 100);
  return mix(0xff, 0xdc) * 65536 + mix(0xd0, 0xe9) * 256 + mix(0x8a, 0xff);
}

/** The tile's background: the lamp's light, dark enough for white text. 0 (the deck's own colour) when it is off. */
export function tileColour(state: LampState): number {
  if (!state.on) return 0;
  if (state.coloured && state.colour) return rgb(state.colour.hue, state.colour.saturation, 62);
  const cold = (state.white ?? 0) / 100;
  const mix = (warm: number, cool: number) => Math.round(warm + (cool - warm) * cold);
  return mix(0xb4, 0x4a) * 65536 + mix(0x6a, 0x7d) * 256 + mix(0x12, 0xa8);
}
