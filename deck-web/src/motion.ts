// A page that follows the finger: a spring that starts with the finger's speed and can be caught at any moment.

/** Where a movement at `velocity` (px/s) would come to rest by itself, as scrolling does. */
export function project(velocity: number, deceleration = 0.998): number {
  return ((velocity / 1000) * deceleration) / (1 - deceleration);
}

/** Beyond an end the content follows less and less. */
export function rubberband(over: number, size: number, constant = 0.55): number {
  return (over * size * constant) / (size + constant * Math.abs(over));
}

/** Critically damped: position and speed after `t` seconds, `x` from its target; `response` in seconds. */
export function spring(x: number, v: number, t: number, response = 0.32): { x: number; v: number } {
  const w = (2 * Math.PI) / response;
  const c = v + w * x;
  const e = Math.exp(-w * t);
  return { x: (x + c * t) * e, v: (v - w * c * t) * e };
}

/** Speed of the last tenth of a second. */
export class Velocity {
  private samples: Array<{ t: number; x: number }> = [];

  add(x: number, t: number): void {
    this.samples.push({ t, x });
    while (this.samples.length > 2 && t - this.samples[0]!.t > 100) this.samples.shift();
  }

  /** px/s; 0 after the finger rested. */
  at(t: number): number {
    const first = this.samples[0];
    const last = this.samples.at(-1);
    if (!first || !last || last.t === first.t || t - last.t > 80) return 0;
    return ((last.x - first.x) / (last.t - first.t)) * 1000;
  }
}

/** One moving value. It glides to `target` from where the value is, with its speed. */
export class Glide {
  v = 0;
  private frame = 0;
  constructor(
    private readonly get: () => number,
    private readonly set: (x: number) => void,
    private readonly rest: number,
    private readonly response = 0.32,
  ) {}
  get running() {
    return this.frame !== 0;
  }
  stop() {
    cancelAnimationFrame(this.frame);
    this.frame = 0;
  }
  to(target: number, v: number, done?: () => void) {
    this.stop();
    this.v = v;
    let last = performance.now();
    const step = (now: number) => {
      const next = spring(this.get() - target, this.v, Math.min(0.05, Math.max(0, now - last) / 1000), this.response);
      last = now;
      this.v = next.v;
      if (Math.abs(next.x) < this.rest && Math.abs(next.v) < this.rest * 20) {
        this.frame = 0;
        this.v = 0;
        this.set(target);
        done?.();
        return;
      }
      this.set(target + next.x);
      this.frame = requestAnimationFrame(step);
    };
    this.frame = requestAnimationFrame(step);
  }
}
