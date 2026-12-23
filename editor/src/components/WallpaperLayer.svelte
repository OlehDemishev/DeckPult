<script lang="ts">
  // Procedural abstract wallpaper renderer matching firmware/src/ui/deck_wallpaper.c 1-to-1.
  // `ground`: on a light deck the same shapes lie on its light background.
  import { hexColor, wallpaperById } from "../lib/wallpapers";

  let {
    wallpaper,
    width = 480,
    height = 320,
    ground,
  }: { wallpaper: string | undefined; width?: number; height?: number; ground?: number } = $props();

  const wp = $derived(wallpaperById(wallpaper));
  const side = $derived(Math.max(width, height));
  const minSide = $derived(Math.min(width, height));
</script>

{#if wp}
  {@const bg = hexColor(ground ?? wp.bg)}
  {@const c1 = hexColor(wp.c1)}
  {@const c2 = hexColor(wp.c2)}
  {@const c3 = hexColor(wp.c3)}
  <svg class="wp-layer" viewBox="0 0 {width} {height}" preserveAspectRatio="none" aria-hidden="true">
    <rect x="0" y="0" {width} {height} fill={bg} />

    {#if wp.family === "orbs"}
      {@const d1 = side * 0.78}
      {@const d2 = side * 0.82}
      {@const d3 = side * 0.46}
      <circle cx={width * 0.18} cy={height * 0.22} r={d1 / 2} fill={c1} fill-opacity="0.15" />
      <circle cx={width * 0.18} cy={height * 0.22} r={(d1 * 0.62) / 2} fill={c1} fill-opacity="0.3" />

      <circle cx={width * 0.84} cy={height * 0.78} r={d2 / 2} fill={c2} fill-opacity="0.15" />
      <circle cx={width * 0.84} cy={height * 0.78} r={(d2 * 0.62) / 2} fill={c2} fill-opacity="0.3" />

      <circle cx={width * 0.78} cy={height * 0.18} r={d3 / 2} fill={c3} fill-opacity="0.1" />
      <circle cx={width * 0.78} cy={height * 0.18} r={(d3 * 0.62) / 2} fill={c3} fill-opacity="0.2" />
    {:else if wp.family === "rings"}
      {@const cx = width * 0.76}
      {@const cy = height * 0.26}
      {@const dGlow1 = side * 0.66}
      {@const dGlow2 = side * 0.58}
      {@const bw = Math.max(2, minSide / 140)}
      <circle {cx} {cy} r={dGlow1 / 2} fill={c3} fill-opacity="0.1" />
      <circle {cx} {cy} r={(dGlow1 * 0.62) / 2} fill={c3} fill-opacity="0.2" />

      <circle cx={width * 0.18} cy={height * 0.85} r={dGlow2 / 2} fill={c1} fill-opacity="0.1" />
      <circle cx={width * 0.18} cy={height * 0.85} r={(dGlow2 * 0.62) / 2} fill={c1} fill-opacity="0.2" />

      {#each [
        { pct: 0.34, color: c1, opa: 0.4 },
        { pct: 0.58, color: c2, opa: 0.3 },
        { pct: 0.84, color: c1, opa: 0.2 },
        { pct: 1.14, color: c2, opa: 0.2 },
      ] as ring, i (i)}
        <circle
          {cx}
          {cy}
          r={Math.max(1, (side * ring.pct) / 2 - bw / 2)}
          fill="none"
          stroke={ring.color}
          stroke-width={bw}
          stroke-opacity={ring.opa}
        />
      {/each}
    {:else if wp.family === "ribbons"}
      {@const bw = width * 0.68}
      {@const bh = Math.max(22, height * 0.15)}
      {@const r = bh / 2}
      {@const lh = Math.max(2, height / 160)}
      <rect x={-bw * 0.18} y={height * 0.12} width={bw} height={bh} rx={r} fill={c1} fill-opacity="0.3" />
      <rect x={width - bw * 0.82} y={height * 0.36} width={bw} height={bh * 1.25} rx={r} fill={c2} fill-opacity="0.3" />
      <rect x={width * 0.08} y={height * 0.68} width={bw * 1.05} height={bh} rx={r} fill={c3} fill-opacity="0.2" />
      <rect x={width * 0.14} y={height * 0.55} width={width * 0.72} height={lh} rx={lh / 2} fill={c1} fill-opacity="0.4" />
    {:else if wp.family === "horizon"}
      {@const dGlow = side * 0.72}
      {@const d1 = side * 1.65}
      {@const d2 = side * 1.5}
      <circle cx={width * 0.5} cy={height * 0.18} r={dGlow / 2} fill={c3} fill-opacity="0.1" />
      <circle cx={width * 0.5} cy={height * 0.18} r={(dGlow * 0.62) / 2} fill={c3} fill-opacity="0.2" />
      <circle cx={width * 0.32} cy={height * 0.46 + d1 / 2} r={d1 / 2} fill={c1} fill-opacity="0.3" />
      <circle cx={width * 0.76} cy={height * 0.58 + d2 / 2} r={d2 / 2} fill={c2} fill-opacity="0.3" />
    {/if}
  </svg>
{/if}

<style>
  .wp-layer {
    position: absolute;
    inset: 0;
    width: 100%;
    height: 100%;
    display: block;
    pointer-events: none;
  }
</style>
