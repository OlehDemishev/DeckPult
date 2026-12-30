<script lang="ts">
  // One page of the deck, in deck pixels: the title with the page dots, and the tiles.
  import TileFace from "../../editor/src/components/TileFace.svelte";
  import type { Theme } from "../../editor/src/lib/geometry/colors";
  import { css } from "../../editor/src/lib/geometry/colors";
  import { metricsFor, pageDots, tileRadius, titleLine } from "../../editor/src/lib/geometry/layout";
  import type { Screen } from "../../editor/src/lib/geometry/screen";
  import { calendarDay, geometryOf } from "./page";
  import type { DeckSession } from "./session.svelte";

  let {
    session,
    pageId,
    screen,
    theme,
    hasWallpaper,
    ringPage = 0,
    scroll = 0,
    pressed = [],
    dial = null,
    onactivate,
  }: {
    session: DeckSession;
    pageId: string;
    screen: Screen;
    theme: Theme;
    hasWallpaper: boolean;
    ringPage?: number;
    /** Carousel: how far its strip is moved, in deck pixels. */
    scroll?: number;
    /** Keys under a finger. */
    pressed?: readonly string[];
    /** The level a finger sets, shown before the computer has answered. */
    dial?: { keyId: string; level: number } | null;
    /** A press from a keyboard or a screen reader. */
    onactivate?: (keyId: string) => void;
  } = $props();

  const page = $derived(session.page(pageId));
  const tiles = $derived(page?.tiles ?? []);
  const geo = $derived(page && geometryOf(screen, page, ringPage));
  const m = $derived(metricsFor(screen.screenClass));
  const pages = $derived(session.layout?.pages ?? []);
  const name = $derived(page?.name ?? "");

  function live(keyId: string) {
    const value = session.live(pageId, keyId);
    return dial?.keyId === keyId ? { ...value, progress: dial.level / 100, valueText: `${dial.level}%` } : value;
  }
</script>

{#if geo}
  <div class="page">
    {#if geo.statusBar}
      {@const sb = geo.statusBar}
      <div class="title" style:left="{sb.title.x}px" style:top="{sb.title.y}px" style:width="{sb.title.w}px" style:font-size="{m.title}px" style:line-height="{sb.title.h}px" style:color={css(theme.text)}>
        {titleLine(screen, name, sb.title.w)}
      </div>
      {#each pageDots(screen, name, sb, pages.findIndex((p) => p.pageId === pageId), pages.length) as d (d.x)}
        <span class="dot" style:left="{d.x}px" style:top="{d.y}px" style:width="{d.w}px" style:height="{d.h}px" style:background={css(d.current ? theme.text : theme.dot)}></span>
      {/each}
    {/if}
    {#if geo.ring}
      {@const r = geo.ring}
      <div class="centre" style:left="{r.centre.x}px" style:top="{r.centre.y}px" style:width="{r.centre.w}px" style:height="{r.centre.h}px" style:gap="{m.gap}px" style:font-size="{m.title}px" style:color={css(theme.text)}>
        {titleLine(screen, name, r.nameWidth)}
        {#if r.rings > 1}
          <div class="dots" style:gap="{m.gap}px">
            {#each Array.from({ length: Math.min(8, r.rings) }, (_, i) => i) as i (i)}
              <span style:width="{m.gap}px" style:height="{m.gap}px" style:background={css(i === r.ringPage ? theme.text : theme.dot)}></span>
            {/each}
          </div>
        {/if}
      </div>
    {/if}
    <div class="strip" style:transform={scroll ? `translateX(${-scroll}px)` : undefined}>
      {#each geo.tiles as box (tiles[box.index]?.keyId ?? box.index)}
        {@const tile = tiles[box.index]!}
        {@const keyId = tile.keyId ?? ""}
        {@const value = live(keyId)}
        {@const today = calendarDay(value.valueText)}
        <div
          class="press"
          class:down={pressed.includes(keyId)}
          style:transform-origin="{box.x + box.w / 2}px {box.y + box.h / 2}px"
        >
          <TileFace ed={session} {screen} {box} {tile} {theme} {hasWallpaper} live={value} calendar={!!today} today={today ?? undefined} />
          <button
            class="shade"
            aria-label={value.label || tile.label || session.t("editor.tile.unnamed")}
            aria-pressed={tile.kind === "TILE_KIND_TOGGLE" ? !!value.on : undefined}
            style:left="{box.x}px"
            style:top="{box.y}px"
            style:width="{box.w}px"
            style:height="{box.h}px"
            style:border-radius={box.circle ? "50%" : `${tileRadius(screen, Math.min(box.w, box.h))}px`}
            style:background={theme.light ? "#000" : "#fff"}
            onclick={(e) => e.detail === 0 && onactivate?.(keyId)}
          ></button>
        </div>
      {/each}
    </div>
  </div>
{/if}

<style>
  .page,
  .strip,
  .press {
    position: absolute;
    inset: 0;
  }
  .title,
  .dot,
  .centre,
  .shade {
    position: absolute;
  }
  .title {
    white-space: pre;
    overflow: hidden;
  }
  .dot,
  .dots span {
    border-radius: 999px;
  }
  .centre {
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    white-space: pre;
  }
  .dots {
    display: flex;
  }
  /* Down at once, back with a little life, as on the board. */
  .press {
    pointer-events: none;
    transition: transform 260ms cubic-bezier(0.34, 1.56, 0.64, 1);
  }
  .press.down {
    transform: scale(0.955);
    transition: transform 90ms ease-out;
  }
  .shade {
    padding: 0;
    border: 0;
    opacity: 0;
    transition: opacity 200ms ease-out;
  }
  .down .shade {
    opacity: 0.12;
    transition-duration: 60ms;
  }
  .shade:focus-visible {
    opacity: 0.2;
    outline: 3px solid #3b8cff;
    outline-offset: 2px;
  }
  @media (prefers-reduced-motion: reduce) {
    .press.down {
      transform: none;
    }
  }
</style>
