<script lang="ts">
  // One tile drawn as the deck draws it, in deck pixels: background, border, icon and label (deck_ui.c tile_refresh).
  import { BRAND_SYMBOLS, SYMBOL_FONT, symbolGlyph, symbolWidth } from "../lib/icons/symbols";
  import { css, ON_OUTLINE, TILE_BORDER, tileColors } from "../lib/geometry/colors";
  import { type TileBox, metricsFor, tileContent } from "../lib/geometry/layout";
  import type { Screen } from "../lib/geometry/screen";
  import type { Tile } from "../lib/model/types";
  import type { Editor } from "../lib/store/editor.svelte";

  let {
    ed,
    screen,
    box,
    tile,
    on = false,
  }: { ed: Editor; screen: Screen; box: TileBox; tile: Tile; on?: boolean } = $props();

  const look = $derived(on && tile.toggleOn ? { label: tile.toggleOn.label ?? "", iconId: tile.toggleOn.iconId, bgColor: tile.toggleOn.bgColor } : { label: tile.label ?? "", iconId: tile.iconId, bgColor: tile.bgColor });
  const colors = $derived(tileColors(look.bgColor, box.index));
  const glyph = $derived(symbolGlyph(look.iconId));
  const imageUrl = $derived(glyph ? "" : ed.iconUrl(look.iconId));
  const image = $derived(imageUrl && imageUrl !== "missing" ? ed.iconSize(look.iconId) : null);
  const m = $derived(metricsFor(screen.screenClass));

  // An uploaded icon is shown at its size, scaled down (never up) to the room the tile has.
  const iconBox = $derived.by(() => {
    if (glyph) return { w: symbolWidth(look.iconId, screen.screenClass), h: SYMBOL_FONT[screen.screenClass].line };
    if (!image) return null;
    const side = Math.min(box.w, box.h);
    const pad = box.circle ? Math.trunc((side * 3) / 20) : Math.trunc(side / 12);
    const roomW = box.circle ? Math.trunc((box.w * 7) / 10) : box.w - 2 * pad - 2;
    const roomH = (box.circle ? Math.trunc((box.h * 7) / 10) : box.h - 2 * pad - 2) - (look.label ? 0 : 0);
    const k = Math.min(1, roomW / image.w, roomH / image.h);
    return { w: Math.max(1, Math.floor(image.w * k)), h: Math.max(1, Math.floor(image.h * k)) };
  });
  const content = $derived(tileContent(screen, box, { label: look.label, icon: iconBox, ownBg: colors.ownBg }));
</script>

<div
  class="tile"
  style:left="{box.x}px"
  style:top="{box.y}px"
  style:width="{box.w}px"
  style:height="{box.h}px"
  style:border-radius="{content.radius}px"
  style:background={css(colors.bg)}
  style:border="{content.border}px solid {css(TILE_BORDER)}"
  style:outline={on ? `${m.outline}px solid ${css(ON_OUTLINE)}` : "none"}
  style:outline-offset="1px"
  aria-hidden="true"
>
  {#if content.icon}
    {#if glyph}
      <span
        class="glyph"
        class:brand={BRAND_SYMBOLS.has(look.iconId?.slice(4) ?? "")}
        style:left="{content.icon.x - content.border}px"
        style:top="{content.icon.y - content.border}px"
        style:width="{content.icon.w}px"
        style:height="{content.icon.h}px"
        style:font-size="{SYMBOL_FONT[screen.screenClass].size}px"
        style:line-height="{content.icon.h}px"
        style:color={css(colors.accent)}>{glyph}</span
      >
    {:else if imageUrl}
      <img
        class="picture"
        src={imageUrl}
        alt=""
        style:left="{content.icon.x - content.border}px"
        style:top="{content.icon.y - content.border}px"
        style:width="{content.icon.w}px"
        style:height="{content.icon.h}px"
      />
    {/if}
  {/if}
  {#if content.label}
    <div
      class="label"
      style:left="{content.label.x - content.border}px"
      style:top="{content.label.y - content.border}px"
      style:width="{content.label.w}px"
      style:height="{content.label.h}px"
      style:font-size="{content.font.size}px"
      style:line-height="{content.font.lineHeight}px"
      style:color={css(colors.text)}
    >
      {#each content.labelLines as line, i (i)}
        <div class="line">{line}</div>
      {/each}
    </div>
  {/if}
</div>

<style>
  .tile {
    position: absolute;
    box-sizing: border-box;
    overflow: hidden;
  }
  .glyph,
  .picture,
  .label {
    position: absolute;
  }
  .glyph {
    font-family: "Deck Symbols";
    font-weight: 900;
    text-align: center;
    white-space: nowrap;
  }
  .glyph.brand {
    font-family: "Deck Brands";
    font-weight: 400;
  }
  .label {
    font-family: "Deck Montserrat";
    font-weight: 500;
    text-align: center;
    overflow: hidden;
  }
  .line {
    white-space: pre;
    overflow: visible;
  }
</style>
