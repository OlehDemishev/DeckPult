<script lang="ts">
  // One tile drawn as the deck draws it, in deck pixels: background, icon and label (deck_ui.c tile_refresh).
  import { SYMBOL_FONT, symbolGlyph, symbolWidth } from "../lib/icons/symbols";
  import { type Day, dayOf, monthView } from "../lib/geometry/calendar";
  import { DARK, type Theme, css, tileColors } from "../lib/geometry/colors";
  import { type TileBox, tileContent } from "../lib/geometry/layout";
  import type { Screen } from "../lib/geometry/screen";
  import type { Tile } from "../lib/model/types";
  import type { Editor } from "../lib/store/editor.svelte";
  import MonthFace from "./MonthFace.svelte";

  let {
    ed,
    screen,
    box,
    tile,
    on = false,
    hasWallpaper = false,
    theme = DARK,
    calendar = false,
    today = dayOf(new Date()),
  }: { ed: Editor; screen: Screen; box: TileBox; tile: Tile; on?: boolean; hasWallpaper?: boolean; theme?: Theme; calendar?: boolean; today?: Day } = $props();

  const names = $derived({
    months: `${ed.t("deck.calendar.months_1")},${ed.t("deck.calendar.months_2")}`.split(","),
    weekdays: ed.t("deck.calendar.weekdays").split(","),
  });
  const month = $derived(calendar ? monthView(screen, box, today, names) : null);
  // A tile too small for the month shows the day over the month's name.
  const day = $derived(calendar && !month ? String(today.day) : "");

  const look = $derived(day ? { label: names.months[today.month - 1] ?? "", iconId: "", bgColor: tile.bgColor } : on && tile.toggleOn ? { label: tile.toggleOn.label ?? "", iconId: tile.toggleOn.iconId, bgColor: tile.toggleOn.bgColor } : { label: tile.label ?? "", iconId: tile.iconId, bgColor: tile.bgColor });
  const colors = $derived(tileColors(look.bgColor, box.index, on, calendar || tile.kind === "TILE_KIND_WIDGET", theme));
  const glyph = $derived(symbolGlyph(look.iconId));
  const imageUrl = $derived(glyph ? "" : ed.iconUrl(look.iconId));
  const image = $derived(imageUrl && imageUrl !== "missing" ? ed.iconSize(look.iconId) : null);

  const iconBox = $derived(
    glyph
      ? { w: symbolWidth(look.iconId, screen.screenClass), h: SYMBOL_FONT[screen.screenClass].line }
      : image && { ...image, picture: true },
  );
  const content = $derived(tileContent(screen, box, { label: look.label, icon: iconBox, valueText: day }));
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
  {#if month}
    <MonthFace view={month} {theme} {screen} />
  {:else}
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
  {#if content.value}
    <div
      class="label"
      style:left="{content.value.x}px"
      style:top="{content.value.y}px"
      style:width="{content.value.w}px"
      style:height="{content.value.h}px"
      style:font-size="{content.valueFont.size}px"
      style:line-height="{content.value.h}px"
      style:color={css(colors.text)}
    >
      {day}
    </div>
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
      style:color={css(content.value && !colors.ownBg ? theme.caption : colors.text)}
    >
      {#each content.labelLines as line, i (i)}
        <div class="line">{line}</div>
      {/each}
    </div>
  {/if}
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
