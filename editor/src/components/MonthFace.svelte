<script lang="ts">
  // The month in a tile, in deck pixels (deck_ui.c month_draw).
  import type { MonthInk, MonthView } from "../lib/geometry/calendar";
  import { TEXT_LIGHT, type Theme, css } from "../lib/geometry/colors";
  import type { Screen } from "../lib/geometry/screen";
  import { SYMBOL_FONT, symbolGlyph } from "../lib/icons/symbols";

  let { view, theme, screen }: { view: MonthView; theme: Theme; screen: Screen } = $props();

  const inks = $derived<Record<MonthInk, string>>({ text: css(theme.text), muted: css(theme.muted), red: css(theme.red), white: css(TEXT_LIGHT) });
</script>

<span
  class="today"
  style:left="{view.today.x}px"
  style:top="{view.today.y}px"
  style:width="{view.today.w}px"
  style:height="{view.today.h}px"
  style:background={inks.red}
></span>
{#each view.texts as t, i (i)}
  <span
    class="text"
    style:left="{t.x}px"
    style:top="{t.y}px"
    style:width="{t.w}px"
    style:font-size="{t.font.size}px"
    style:line-height="{t.h}px"
    style:text-align={t.align}
    style:color={inks[t.ink]}>{t.text}</span
  >
{/each}
{#each view.arrows as a (a.iconId)}
  <span
    class="arrow"
    style:left="{a.x}px"
    style:top="{a.y}px"
    style:width="{a.w}px"
    style:font-size="{SYMBOL_FONT[screen.screenClass].size}px"
    style:line-height="{a.h}px"
    style:color={inks.muted}>{symbolGlyph(a.iconId)}</span
  >
{/each}

<style>
  .today,
  .text,
  .arrow {
    position: absolute;
    white-space: pre;
  }
  .today {
    border-radius: 50%;
  }
  .text {
    font-family: "Deck Text";
    font-weight: 600;
  }
  .arrow {
    font-family: "Deck Symbols";
    font-weight: 400;
    text-align: center;
  }
</style>
