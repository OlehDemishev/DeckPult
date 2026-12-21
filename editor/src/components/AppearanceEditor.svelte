<script lang="ts">
  // Deck-wide appearance: page transition style + 24 built-in abstract procedural wallpapers.
  import type { MessageKey } from "../lib/i18n";
  import { TRANSITION_NAMES } from "../lib/model/commands";
  import type { Editor } from "../lib/store/editor.svelte";
  import { WALLPAPER_FAMILIES, WALLPAPERS, wallpaperById, type WallpaperFamily } from "../lib/wallpapers";
  import WallpaperLayer from "./WallpaperLayer.svelte";

  let { ed }: { ed: Editor } = $props();

  type Filter = "all" | WallpaperFamily;
  let filter = $state<Filter>("all");

  const activeWp = $derived(wallpaperById(ed.wallpaper));
  const visibleWallpapers = $derived(
    filter === "all" ? WALLPAPERS : WALLPAPERS.filter((w) => w.family === filter),
  );
  const filters: readonly Filter[] = ["all", ...WALLPAPER_FAMILIES];
</script>

<div class="field">
  <span class="label" id="transition-label">{ed.t("editor.transition.title")}</span>
  <div class="segmented" role="radiogroup" aria-labelledby="transition-label">
    {#each TRANSITION_NAMES as name (name)}
      <button
        role="radio"
        aria-checked={ed.transition === name}
        onclick={() => ed.setTransition(name)}
      >
        {ed.t(`editor.transition.${name}` as MessageKey)}
      </button>
    {/each}
  </div>
  <p class="hint">{ed.t("editor.transition.hint")}</p>
</div>

<div class="field">
  <div class="wp-head">
    <span class="label" id="wallpaper-label">{ed.t("editor.wallpaper.title")}</span>
    <span class="meta">
      {activeWp ? ed.t(`editor.wallpaper.item.${activeWp.slug}` as MessageKey) : ed.t("editor.wallpaper.none")}
    </span>
  </div>

  <div class="wp-tabs" role="tablist" aria-label={ed.t("editor.wallpaper.title")}>
    {#each filters as f (f)}
      <button
        class="wp-tab"
        role="tab"
        aria-selected={filter === f}
        onclick={() => (filter = f)}
      >
        {ed.t(`editor.wallpaper.family.${f}` as MessageKey)}
      </button>
    {/each}
  </div>

  <div class="wp-grid" role="radiogroup" aria-labelledby="wallpaper-label">
    {#if filter === "all"}
      <button
        class="wp-swatch solid"
        role="radio"
        aria-checked={!ed.wallpaper}
        aria-label={ed.t("editor.wallpaper.none")}
        title={ed.t("editor.wallpaper.none")}
        onclick={() => ed.setWallpaper("")}
      >
        <span class="solid-dot"></span>
      </button>
    {/if}
    {#each visibleWallpapers as wp (wp.id)}
      {@const label = ed.t(`editor.wallpaper.item.${wp.slug}` as MessageKey)}
      <button
        class="wp-swatch"
        role="radio"
        aria-checked={ed.wallpaper === wp.id}
        aria-label={label}
        title={label}
        onclick={() => ed.setWallpaper(wp.id)}
      >
        <WallpaperLayer wallpaper={wp.id} width={180} height={120} />
      </button>
    {/each}
  </div>
  <p class="hint">{ed.t("editor.wallpaper.hint")}</p>
</div>

<style>
  .wp-head {
    display: flex;
    align-items: baseline;
    justify-content: space-between;
    gap: 8px;
  }
  .wp-tabs {
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
    margin-bottom: 8px;
  }
  .wp-tab {
    height: 22px;
    padding: 0 8px;
    border-radius: 999px;
    border: 1px solid var(--border);
    background: transparent;
    color: var(--muted);
    font-size: 11px;
    cursor: pointer;
    transition:
      background-color 140ms var(--ease),
      color 140ms var(--ease),
      border-color 140ms var(--ease);
  }
  .wp-tab:hover {
    color: var(--text);
    border-color: var(--border-strong);
  }
  .wp-tab[aria-selected="true"] {
    background: color-mix(in srgb, var(--accent) 18%, transparent);
    border-color: color-mix(in srgb, var(--accent) 55%, transparent);
    color: var(--text);
  }
  .wp-grid {
    display: grid;
    grid-template-columns: repeat(4, 1fr);
    gap: 6px;
  }
  .wp-swatch {
    position: relative;
    aspect-ratio: 3 / 2;
    padding: 0;
    border: 1px solid rgb(255 255 255 / 0.12);
    border-radius: 6px;
    overflow: hidden;
    background: #0d0f12;
    cursor: pointer;
    transition:
      transform 140ms var(--ease),
      border-color 140ms var(--ease),
      box-shadow 140ms var(--ease);
  }
  .wp-swatch:hover {
    transform: translateY(-1px);
    border-color: rgb(255 255 255 / 0.34);
  }
  .wp-swatch:active {
    transform: scale(0.96);
  }
  .wp-swatch[aria-checked="true"] {
    border-color: var(--accent);
    box-shadow:
      0 0 0 1px var(--accent),
      0 2px 8px color-mix(in srgb, var(--accent) 35%, transparent);
  }
  .wp-swatch.solid {
    display: grid;
    place-items: center;
    background: #0d0f12;
  }
  .solid-dot {
    width: 14px;
    height: 14px;
    border-radius: 50%;
    border: 1.5px solid rgb(255 255 255 / 0.28);
    background: #1a1f27;
  }
  @media (prefers-reduced-motion: reduce) {
    .wp-swatch {
      transition: border-color 120ms linear, box-shadow 120ms linear;
    }
    .wp-swatch:hover,
    .wp-swatch:active {
      transform: none;
    }
  }
</style>
