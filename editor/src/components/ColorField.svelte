<script lang="ts">
  // Tile colour: none (the deck's own), a few swatches, or any colour. Pure black means "none" on the deck.
  import { SWATCHES, css, parseHex } from "../lib/geometry/colors";
  import type { Editor } from "../lib/store/editor.svelte";

  let { ed, value, onchange }: { ed: Editor; value: number | undefined; onchange: (v: number | undefined) => void } = $props();
  const custom = $derived(value !== undefined && !SWATCHES.includes(value));
</script>

<div class="field">
  <span class="label" id="color-label">{ed.t("editor.tile.color")}</span>
  <div class="row" role="radiogroup" aria-labelledby="color-label">
    <button class="sw none" role="radio" aria-checked={!value} aria-label={ed.t("editor.tile.color_none")} title={ed.t("editor.tile.color_none")} onclick={() => onchange(undefined)}></button>
    {#each SWATCHES as c (c)}
      <button class="sw" role="radio" aria-checked={value === c} style:background={css(c)} aria-label={css(c)} title={css(c)} onclick={() => onchange(c)}></button>
    {/each}
    <label class="sw pick" class:checked={custom} style:background={custom ? css(value!) : undefined} title={ed.t("editor.tile.color_custom")}>
      <span class="visually-hidden">{ed.t("editor.tile.color_custom")}</span>
      <input
        type="color"
        value={value ? css(value) : "#2d8cff"}
        onchange={(e) => {
          const v = parseHex((e.currentTarget as HTMLInputElement).value);
          onchange(v ? v : 0x010101);
        }}
      />
    </label>
  </div>
</div>

<style>
  .row {
    display: flex;
    flex-wrap: wrap;
    gap: 6px;
  }
  .sw {
    position: relative;
    width: 22px;
    height: 22px;
    padding: 0;
    border-radius: 50%;
    border: 1px solid rgb(0 0 0 / 0.15);
    transition: transform 120ms var(--ease);
  }
  .sw:hover {
    transform: scale(1.1);
  }
  .sw[aria-checked="true"],
  .sw.checked {
    box-shadow:
      0 0 0 2px var(--panel),
      0 0 0 4px var(--accent);
  }
  .none {
    background:
      linear-gradient(135deg, transparent calc(50% - 1px), var(--danger) calc(50% - 1px), var(--danger) calc(50% + 1px), transparent calc(50% + 1px)),
      #1c232b;
  }
  .pick {
    background: conic-gradient(#ff5b5b, #ffd65b, #5bff8a, #5bd6ff, #8a5bff, #ff5bd6, #ff5b5b);
    overflow: hidden;
  }
  .pick input {
    position: absolute;
    inset: 0;
    opacity: 0;
    width: 100%;
    height: 100%;
    cursor: pointer;
  }
  .pick:focus-within {
    box-shadow: 0 0 0 3px var(--accent-soft);
  }
</style>
