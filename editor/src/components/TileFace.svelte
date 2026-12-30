<script lang="ts" module>
  import type { MessageKey } from "../lib/i18n";

  /** What a tile needs from its surroundings: the editor, or the web deck (deck-web/). */
  export interface TileHost {
    t: (key: MessageKey) => string;
    /** Address of an uploaded icon; "" while it loads, "missing" if there is none. */
    iconUrl: (iconId: string | undefined) => string;
    iconSize: (iconId: string | undefined) => { w: number; h: number } | null;
  }
</script>

<script lang="ts">
  // One tile drawn as the deck draws it, in deck pixels: background, icon and label (deck_ui.c tile_refresh).
  import { SYMBOL_FONT, symbolGlyph, symbolWidth } from "../lib/icons/symbols";
  import { type Day, dayOf, monthView } from "../lib/geometry/calendar";
  import { DARK, type Theme, css, mix, tileColors } from "../lib/geometry/colors";
  import { type TileBox, ringButtonValue, ringContent, tileContent } from "../lib/geometry/layout";
  import type { Screen } from "../lib/geometry/screen";
  import type { LiveTile } from "../lib/bridge/types";
  import type { Tile } from "../lib/model/types";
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
    live = null,
    held = false,
    today = dayOf(new Date()),
    // `held`: the inspector edits this toggle; it shows that state, not the live one.
  }: { ed: TileHost; screen: Screen; box: TileBox; tile: Tile; on?: boolean; hasWallpaper?: boolean; theme?: Theme; calendar?: boolean; live?: LiveTile | null; held?: boolean; today?: Day } = $props();

  const names = $derived({
    months: `${ed.t("deck.calendar.months_1")},${ed.t("deck.calendar.months_2")}`.split(","),
    weekdays: ed.t("deck.calendar.weekdays").split(","),
  });
  const month = $derived(calendar ? monthView(screen, box, today, names) : null);
  // A tile too small for the month shows the day over the month's name.
  const day = $derived(calendar && !month ? String(today.day) : "");

  // What the computer sent goes over the layout's own look, as in deck_tile_view_for_page().
  const isOn = $derived(on || (!!live?.on && !held));
  const look = $derived.by(() => {
    if (day) return { label: names.months[today.month - 1] ?? "", iconId: "", bgColor: live?.bgColor ?? tile.bgColor };
    const own = isOn && tile.toggleOn ? tile.toggleOn : tile;
    return { label: live?.label ?? own.label ?? "", iconId: live?.iconId ?? own.iconId, bgColor: live?.bgColor ?? own.bgColor };
  });
  const dial = $derived(tile.kind === "TILE_KIND_ENCODER");
  const valueText = $derived(day || (live?.valueText ?? "") || (dial ? "L1" : ""));
  const progress = $derived(!calendar && live?.progress !== undefined ? Math.round(Math.min(1, Math.max(0, live.progress)) * 100) : null);
  const neutral = $derived(calendar || (tile.kind === "TILE_KIND_WIDGET" && progress === null));
  const colors = $derived(tileColors(look.bgColor, box.index, isOn || !!live?.bgColor, neutral, theme));
  const ring = $derived(progress !== null && !dial ? ringContent(screen, box, valueText, look.label) : null);
  const shownValue = $derived(box.circle && box.w < screen.width / 2 ? ringButtonValue(screen, box.w, valueText, progress !== null).text : valueText);
  const glyph = $derived(symbolGlyph(look.iconId));
  const imageUrl = $derived(glyph ? "" : ed.iconUrl(look.iconId));
  const image = $derived(imageUrl && imageUrl !== "missing" ? ed.iconSize(look.iconId) : null);

  const iconBox = $derived(
    glyph
      ? { w: symbolWidth(look.iconId, screen.screenClass), h: SYMBOL_FONT[screen.screenClass].line }
      : image && { ...image, picture: true },
  );
  const content = $derived(tileContent(screen, box, { label: look.label, icon: iconBox, valueText, progress: progress !== null, dial }));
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
  {:else if ring && progress !== null}
    {@const r = (ring.ring.w - ring.stroke) / 2}
    <svg class="ring" style:left="{ring.ring.x}px" style:top="{ring.ring.y}px" width={ring.ring.w} height={ring.ring.h}>
      <g fill="none" stroke-width={ring.stroke} transform="rotate(-90 {ring.ring.w / 2} {ring.ring.h / 2})">
        <circle cx={ring.ring.w / 2} cy={ring.ring.h / 2} {r} stroke={css(mix(colors.accent, colors.bg, 28))} />
        {#if progress > 0}
          <circle class="level" cx={ring.ring.w / 2} cy={ring.ring.h / 2} {r} stroke={css(colors.accent)} stroke-linecap="round" pathLength="100" stroke-dasharray="{progress} 200" />
        {/if}
      </g>
    </svg>
    <div
      class="label"
      style:left="{ring.value.x}px"
      style:top="{ring.value.y}px"
      style:width="{ring.value.w}px"
      style:font-size="{ring.value.font.size}px"
      style:line-height="{ring.value.h}px"
      style:color={css(colors.text)}
    >
      {ring.value.text}
    </div>
    {#if ring.label}
      <div
        class="label line"
        style:left="{ring.label.x}px"
        style:top="{ring.label.y}px"
        style:width="{ring.label.w}px"
        style:font-size="{content.font.size}px"
        style:line-height="{ring.label.h}px"
        style:color={css(colors.text)}
      >
        {ring.labelLine}
      </div>
    {/if}
  {:else}
  {#if content.bar && progress !== null}
    <div
      class="bar"
      style:left="{content.bar.x}px"
      style:top="{content.bar.y}px"
      style:width="{content.bar.w}px"
      style:height="{content.bar.h}px"
      style:background="{css(colors.accent)}4d"
    >
      <div class="fill" style:width="{progress}%" style:background={css(colors.accent)}></div>
    </div>
  {:else if box.circle && progress}
    {@const stroke = Math.max(3, Math.trunc(Math.min(box.w, box.h) / 14))}
    <svg class="ring" style:left="0" style:top="0" width={box.w} height={box.h}>
      <circle
        fill="none"
        cx={box.w / 2}
        cy={box.h / 2}
        r={(box.w - stroke) / 2}
        stroke={css(colors.accent)}
        stroke-width={stroke}
        stroke-linecap="round"
        pathLength="100"
        stroke-dasharray="{progress} 200"
        transform="rotate(-90 {box.w / 2} {box.h / 2})"
      />
    </svg>
  {/if}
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
      {shownValue}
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
      style:color={css(neutral && !colors.ownBg && content.value ? theme.caption : colors.text)}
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
  .ring,
  .bar,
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
  .bar,
  .fill {
    border-radius: 999px;
  }
  .fill {
    height: 100%;
  }
  .level {
    transition: stroke-dasharray 350ms ease-out;
  }
  @media (prefers-reduced-motion: reduce) {
    .level {
      transition: none;
    }
  }
  .line {
    white-space: pre;
    overflow: visible;
  }
</style>
