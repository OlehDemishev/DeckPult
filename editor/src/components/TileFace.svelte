<script lang="ts">
  // One tile drawn as the deck draws it, in deck pixels: background, icon and label (deck_ui.c tile_refresh).
  import { SYMBOL_FONT, symbolGlyph, symbolWidth } from "../lib/icons/symbols";
  import { css, tileColors } from "../lib/geometry/colors";
  import { type TileBox, tileContent } from "../lib/geometry/layout";
  import type { Screen } from "../lib/geometry/screen";
  import type { Tile } from "../lib/model/types";
  import type { Editor } from "../lib/store/editor.svelte";

  let {
    ed,
    screen,
    box,
    tile,
    on = false,
    hasWallpaper = false,
  }: { ed: Editor; screen: Screen; box: TileBox; tile: Tile; on?: boolean; hasWallpaper?: boolean } = $props();

  const look = $derived(on && tile.toggleOn ? { label: tile.toggleOn.label ?? "", iconId: tile.toggleOn.iconId, bgColor: tile.toggleOn.bgColor } : { label: tile.label ?? "", iconId: tile.iconId, bgColor: tile.bgColor });
  const colors = $derived(tileColors(look.bgColor, box.index, on, tile.kind === "TILE_KIND_WIDGET"));
  const glyph = $derived(symbolGlyph(look.iconId));
  const imageUrl = $derived(glyph ? "" : ed.iconUrl(look.iconId));
  const image = $derived(imageUrl && imageUrl !== "missing" ? ed.iconSize(look.iconId) : null);

  const iconBox = $derived(
    glyph
      ? { w: symbolWidth(look.iconId, screen.screenClass), h: SYMBOL_FONT[screen.screenClass].line }
      : image && { ...image, picture: true },
  );
  const content = $derived(tileContent(screen, box, { label: look.label, icon: iconBox }));
  const tileBg = $derived(!colors.ownBg && hasWallpaper ? `${css(colors.bg)}cc` : css(colors.bg));
</script>

<div
  class="tile"
  style:left="{box.x}px"
  style:top="{box.y}px"
  style:width="{box.w}px"
  style:height="{box.h}px"
  style:border-radius="{content.radius}px"
  style:background={tileBg}
  aria-hidden="true"
>
  {#if content.icon}
    {#if glyph}
      <span
        class="glyph"
        style:left="{content.icon.x}px"
        style:top="{content.icon.y}px"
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
        style:left="{content.icon.x}px"
        style:top="{content.icon.y}px"
        style:width="{content.icon.w}px"
        style:height="{content.icon.h}px"
      />
    {/if}
  {/if}
  {#if content.label}
    <div
      class="label"
      style:left="{content.label.x}px"
      style:top="{content.label.y}px"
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
    font-weight: 400;
    text-align: center;
    white-space: nowrap;
  }
  .label {
    font-family: "Deck Text";
    font-weight: 600;
    text-align: center;
    overflow: hidden;
  }
  .line {
    white-space: pre;
    overflow: visible;
  }
</style>
