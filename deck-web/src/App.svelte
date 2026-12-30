<script lang="ts">
  // The whole screen: the current page, what a finger does with it, and the way from page to page. A page follows the
  // finger; let go, it glides on with the finger's speed and can be caught again. A folder opens out of its tile.
  import { onMount } from "svelte";
  import WallpaperLayer from "../../editor/src/components/WallpaperLayer.svelte";
  import { css, themeOf } from "../../editor/src/lib/geometry/colors";
  import { type Rect, metricsFor, tileRadius } from "../../editor/src/lib/geometry/layout";
  import { createTranslator, pickLocale } from "../../editor/src/lib/i18n";
  import { wallpaperById } from "../../editor/src/lib/wallpapers";
  import { SwipeAction, SwipeDirection, TileKind } from "../../tools/virtual-deck/src/index.js";
  import { Glide, project, rubberband, Velocity } from "./motion";
  import { Dial, geometryOf, tileAt } from "./page";
  import PageView from "./PageView.svelte";
  import { fit } from "./screen";
  import type { DeckSession } from "./session.svelte";

  let { session }: { session: DeckSession | null } = $props();

  const t = $derived(session?.t ?? createTranslator(pickLocale(navigator.languages)));

  const SLOP = 10;
  const LONG_PRESS_MS = 400;
  const DIAL_HOLD_MS = 600;
  /** Deck pixels a finger has to go, or would go on to, for a swipe that presses keys. */
  const KEY_SWIPE = 120;

  let width = $state(window.innerWidth);
  let height = $state(window.innerHeight);
  const view = $derived(fit(width || 1, height || 1));
  const screen = $derived(view.screen);
  $effect(() => session?.resize(screen));

  const theme = $derived(themeOf(session?.settings.light));
  const wallpaper = $derived(session?.layout?.wallpaper || undefined);
  const hasWallpaper = $derived(!!wallpaperById(wallpaper));
  const pageId = $derived(session?.pageId ?? "");
  const page = $derived(session?.page(pageId));
  let ringPage = $state(0);
  let scroll = $state(0);
  const geo = $derived(page && geometryOf(screen, page, ringPage));
  const maxScroll = $derived(geo?.carousel ? Math.max(0, (geo.tiles.length - 1) * (geo.carousel.cardW + geo.carousel.gap)) : 0);

  $effect(() => {
    document.documentElement.style.background = css(theme.bg);
    document.documentElement.lang = session?.locale ?? pickLocale(navigator.languages);
  });

  const calm = () => matchMedia("(prefers-reduced-motion: reduce)").matches;

  // ---- Swipes -------------------------------------------------------------------------------------------------------

  /** How far the page is moved, in deck pixels, along one axis. */
  let offset = $state(0);
  let axis = $state<"x" | "y">("x");
  /** The page that was left by the last swipe, and the side it is on, until the movement ends. */
  let leaving = $state<{ pageId: string; side: number } | null>(null);
  const glide = new Glide(() => offset, (x) => (offset = x), 0.4);
  const length = $derived(axis === "x" ? screen.width : screen.height);

  const directionOf = (o: number) =>
    axis === "x" ? (o < 0 ? SwipeDirection.LEFT : SwipeDirection.RIGHT) : o < 0 ? SwipeDirection.UP : SwipeDirection.DOWN;

  /** The page beside the current one, on the side that is coming into view. */
  const neighbour = $derived.by(() => {
    if (!session || !offset) return null;
    const side = offset > 0 ? -1 : 1;
    const id = leaving?.side === side ? leaving.pageId : (void pageId, session.deck.swipeEffect(directionOf(offset))?.pageId);
    return id ? { pageId: id, side } : null;
  });

  function settle(v: number) {
    if (calm()) {
      offset = 0;
      leaving = null;
      return;
    }
    glide.to(0, v, () => (leaving = null));
  }

  function endSwipe(raw: number, v: number) {
    if (!session) return;
    const direction = directionOf(raw);
    const effect = session.deck.swipeEffect(direction);
    const goal = raw + project(v);
    const sameWay = Math.sign(goal) === Math.sign(raw);
    if (effect?.action === SwipeAction.HID && sameWay && Math.abs(goal) > KEY_SWIPE) {
      session.deck.swipe(direction);
    } else if (effect?.pageId && sameWay && Math.abs(goal) > length / 2 && (!leaving || leaving.pageId === effect.pageId || leaving.side !== (raw > 0 ? -1 : 1))) {
      const from = pageId;
      const side = raw > 0 ? 1 : -1;
      swiped = effect.pageId;
      session.deck.swipe(direction);
      session.touched();
      leaving = { pageId: from, side };
      offset = raw - side * length;
    }
    settle(v);
  }

  // ---- Folders and other changes of the page ------------------------------------------------------------------------

  /** The page on top that opens out of `rect` (`open` goes to 1) or goes back into it (to 0). */
  let zoom = $state<{ top: string; below: string; rect: Rect | null } | null>(null);
  let open = $state(0);
  const zoomGlide = new Glide(() => open, (x) => (open = x), 0.002, 0.36);
  let shownPage = "";
  let shownLayout: unknown;
  /** The page a swipe has just led to: it needs no other movement. */
  let swiped = "";

  /** The tile of `on` that opens `target`. */
  function tileTo(target: string, on: string): Rect | null {
    const at = session?.page(on);
    if (!at) return null;
    const index = (at.tiles ?? []).findIndex((x) => x.kind === "TILE_KIND_FOLDER" && x.targetPageId === target);
    return geometryOf(screen, at).tiles.find((b) => b.index === index) ?? null;
  }

  $effect.pre(() => {
    const now = pageId;
    const layout = session?.layout;
    if (now === shownPage && layout === shownLayout) return;
    const before = shownPage;
    const sameLayout = layout === shownLayout;
    shownPage = now;
    shownLayout = layout;
    if (before !== now) {
      ringPage = 0;
      scrollGlide.stop();
      scroll = 0;
    }
    if (swiped === now) {
      swiped = "";
      zoomGlide.stop();
      zoom = null;
      return;
    }
    glide.stop();
    offset = 0;
    leaving = null;
    if (!before || !now || before === now || !sameLayout) {
      zoomGlide.stop();
      zoom = null;
      return;
    }
    if (zoom && zoom.below === now && zoom.top === before) return zoomGlide.to(0, zoomGlide.v, () => (zoom = null));
    if (zoom && zoom.top === now && zoom.below === before) return zoomGlide.to(1, zoomGlide.v, () => (zoom = null));
    const back = tileTo(before, now);
    const forth = back ? null : tileTo(now, before);
    zoom = back ? { top: before, below: now, rect: back } : { top: now, below: before, rect: forth };
    open = back ? 1 : 0;
    zoomGlide.to(back ? 0 : 1, 0, () => (zoom = null));
  });

  const layers = $derived.by(() => {
    if (zoom) return [zoom.below, zoom.top];
    return neighbour ? [pageId, neighbour.pageId] : [pageId];
  });

  function layerStyle(id: string): string {
    if (zoom) {
      if (id !== zoom.top) return "";
      const p = Math.min(1, Math.max(0, open));
      const r = zoom.rect;
      if (!r || calm()) return `opacity:${p}`;
      // One scale for both directions; the clip makes up for the other shape.
      const s = Math.max(r.w / screen.width, r.h / screen.height);
      const k = s + (1 - s) * p;
      const w = (r.w + (screen.width - r.w) * p) / k;
      const h = (r.h + (screen.height - r.h) * p) / k;
      const x = (r.x + r.w / 2) * (1 - p) + (screen.width / 2) * p;
      const y = (r.y + r.h / 2) * (1 - p) + (screen.height / 2) * p;
      const cut = `${Math.max(0, (screen.height - h) / 2)}px ${Math.max(0, (screen.width - w) / 2)}px`;
      const radius = (tileRadius(screen, Math.min(r.w, r.h)) * (1 - p)) / k;
      return `transform:translate(${x - screen.width / 2}px,${y - screen.height / 2}px) scale(${k});clip-path:inset(${cut} round ${radius}px);opacity:${Math.min(1, p * 5)}`;
    }
    if (!offset) return "";
    const beside = neighbour && id === neighbour.pageId && id !== pageId ? neighbour.side * length : 0;
    // Nothing beside it: the page gives way less and less.
    const at = (neighbour ? offset : rubberband(offset, length)) + beside;
    return `transform:translate${axis === "x" ? "X" : "Y"}(${at}px)`;
  }

  // ---- Fingers ------------------------------------------------------------------------------------------------------

  type Finger = {
    x: number;
    y: number;
    keyId: string | null;
    dial: boolean;
    turning: { dial: Dial; horizontal: boolean; x: number; y: number } | null;
    state: "press" | "swipe" | "scroll" | "done";
    /** Where the swipe or scroll was when this finger took it. */
    from: number;
    speed: Velocity;
    timer?: ReturnType<typeof setTimeout>;
  };
  const fingers = new Map<number, Finger>();
  let pressed = $state<string[]>([]);
  let dialShown = $state<{ keyId: string; level: number } | null>(null);
  let dialTimer: ReturnType<typeof setTimeout> | undefined;
  const scrollGlide = new Glide(() => scroll, (x) => (scroll = x), 0.4);
  let surface: HTMLDivElement;

  const release = (f: Finger) => {
    clearTimeout(f.timer);
    if (f.keyId) pressed = pressed.filter((k) => k !== f.keyId);
  };

  function point(e: PointerEvent) {
    const r = surface.getBoundingClientRect();
    return { x: (e.clientX - r.left) / view.scale, y: (e.clientY - r.top) / view.scale };
  }

  /** A change on the page itself (a folder, a toggle) shows at once. */
  function press(keyId: string, long = false) {
    if (!session || !session.deck.tile(session.deck.currentPageId, keyId)) return;
    if (session.deck.tile(session.deck.currentPageId, keyId)!.tile.kind === TileKind.ENCODER) session.deck.turn(keyId, 0, true);
    else {
      try {
        session.deck.press(keyId, { long });
      } catch {
        return; // a folder whose page is gone
      }
    }
    session.touched();
  }

  function down(e: PointerEvent) {
    if (e.button !== 0) return;
    if (wake()) return;
    if (!session || !geo) return;
    const p = point(e);
    surface.setPointerCapture(e.pointerId);
    const f: Finger = { ...p, keyId: null, dial: false, turning: null, state: "press", from: 0, speed: new Velocity() };
    fingers.set(e.pointerId, f);
    // A page on its way is caught where it is.
    if (glide.running && Math.abs(offset) > SLOP) {
      glide.stop();
      return beginSwipe(f, p, e.timeStamp);
    }
    const inStrip = !!geo.carousel && p.y >= geo.carousel.top;
    if (inStrip && scrollGlide.running) {
      scrollGlide.stop();
      return beginScroll(f, p, e.timeStamp);
    }
    const box = tileAt(geo, p.x + (geo.carousel ? scroll : 0), p.y);
    const tile = box && page?.tiles?.[box.index];
    if (!tile?.keyId) return;
    f.keyId = tile.keyId;
    f.dial = tile.kind === "TILE_KIND_ENCODER";
    pressed = [...pressed, tile.keyId];
    if (!f.dial)
      f.timer = setTimeout(() => {
        f.state = "done";
        release(f);
        press(f.keyId!, true);
      }, LONG_PRESS_MS);
  }

  const busy = (state: Finger["state"]) => [...fingers.values()].some((f) => f.state === state);

  function beginSwipe(f: Finger, p: { x: number; y: number }, time: number) {
    f.state = "swipe";
    f.x = p.x;
    f.y = p.y;
    f.from = offset;
    f.speed.add(offset, time);
  }

  function beginScroll(f: Finger, p: { x: number; y: number }, time: number) {
    f.state = "scroll";
    f.x = p.x;
    f.from = scroll;
    f.speed.add(scroll, time);
  }

  function move(e: PointerEvent) {
    const f = fingers.get(e.pointerId);
    if (!f || f.state === "done") return;
    const p = point(e);
    if (f.turning) return turn(f, p);
    if (f.state === "press") {
      const dx = p.x - f.x;
      const dy = p.y - f.y;
      if (Math.hypot(dx, dy) * view.scale < SLOP) return;
      release(f);
      if (f.dial) return beginTurn(f, p, Math.abs(dx) >= Math.abs(dy));
      const horizontal = Math.abs(dx) >= Math.abs(dy);
      if (horizontal && geo?.carousel && f.y >= geo.carousel.top && !busy("scroll")) return beginScroll(f, p, e.timeStamp);
      if (busy("swipe") || zoom) {
        f.state = "done";
        return;
      }
      glide.stop();
      offset = 0;
      leaving = null;
      axis = horizontal ? "x" : "y";
      return beginSwipe(f, p, e.timeStamp);
    }
    if (f.state === "swipe") {
      offset = Math.max(-length, Math.min(length, f.from + (axis === "x" ? p.x - f.x : p.y - f.y)));
      f.speed.add(offset, e.timeStamp);
    } else {
      scroll = f.from + f.x - p.x;
      f.speed.add(scroll, e.timeStamp);
    }
  }

  function up(e: PointerEvent) {
    const f = fingers.get(e.pointerId);
    if (!f) return;
    fingers.delete(e.pointerId);
    release(f);
    const cancelled = e.type === "pointercancel";
    if (f.turning) {
      clearTimeout(dialTimer);
      // Until the computer's answers to the last steps are here.
      dialTimer = setTimeout(() => (dialShown = null), DIAL_HOLD_MS);
      return;
    }
    if (f.state === "swipe") {
      const v = f.speed.at(e.timeStamp);
      return cancelled || !offset ? settle(0) : endSwipe(offset, v);
    }
    if (f.state === "scroll") {
      const step = geo?.carousel ? geo.carousel.cardW + geo.carousel.gap : 1;
      const v = f.speed.at(e.timeStamp);
      const target = Math.min(maxScroll, Math.max(0, Math.round((scroll + project(v)) / step) * step));
      if (calm()) scroll = target;
      else scrollGlide.to(target, v);
      return;
    }
    if (f.state !== "press" || cancelled) return;
    if (f.keyId) return press(f.keyId);
    if (geo?.ring && Math.hypot(f.x - geo.ring.cx, f.y - geo.ring.cy) < geo.ring.inner / 2) ringPage = (ringPage + 1) % geo.ring.rings;
  }

  function beginTurn(f: Finger, p: { x: number; y: number }, horizontal: boolean) {
    const box = geo?.tiles.find((b) => page?.tiles?.[b.index]?.keyId === f.keyId);
    if (!session || !box) return;
    clearTimeout(dialTimer);
    const progress = session.live(pageId, f.keyId!).progress;
    // A second turn goes on from the first, whose answers may still be on their way.
    const from = progress === undefined ? null : dialShown?.keyId === f.keyId ? dialShown.level : Math.round(Math.min(1, Math.max(0, progress)) * 100);
    f.turning = { dial: new Dial(from, box.w), horizontal, ...p };
    dialShown = from === null ? null : { keyId: f.keyId!, level: from };
  }

  function turn(f: Finger, p: { x: number; y: number }) {
    const { dial, horizontal, x, y } = f.turning!;
    const steps = dial.move(horizontal ? p.x - x : y - p.y);
    if (!steps) return;
    try {
      session!.deck.turn(f.keyId!, steps);
    } catch {
      return; // the page changed under the finger
    }
    if (dial.level !== null) dialShown = { keyId: f.keyId!, level: dial.level };
  }

  // ---- The screen going off -----------------------------------------------------------------------------------------

  let asleep = $state(false);
  let sleepTimer: ReturnType<typeof setTimeout> | undefined;
  const sleepAfter = $derived(session?.settings.sleepAfterS ?? 0);
  const screenOn = $derived(session?.screenOn ?? true);

  function restartSleep() {
    clearTimeout(sleepTimer);
    if (sleepAfter > 0) sleepTimer = setTimeout(() => (asleep = true), sleepAfter * 1000);
  }
  $effect(() => {
    asleep = !screenOn;
    restartSleep();
    return () => clearTimeout(sleepTimer);
  });

  /** The touch that lights the screen does nothing else. */
  function wake(): boolean {
    restartSleep();
    if (!asleep) return false;
    asleep = false;
    if (session) session.deck.screenOn = true;
    session?.touched();
    return true;
  }

  // ---- Around the deck ----------------------------------------------------------------------------------------------

  let full = $state(!!document.fullscreenElement);
  const canFill = document.fullscreenEnabled && !matchMedia("(display-mode: standalone)").matches;

  /** A short break in the network is no news. */
  let away = $state(false);
  $effect(() => {
    if (session?.status !== "connecting") return void (away = false);
    const timer = setTimeout(() => (away = true), 1500);
    return () => clearTimeout(timer);
  });

  onMount(() => {
    const fullChanged = () => (full = !!document.fullscreenElement);
    // Safari zooms with two fingers whatever the page says.
    const no = (e: Event) => e.preventDefault();
    document.addEventListener("fullscreenchange", fullChanged);
    document.addEventListener("gesturestart", no);
    document.addEventListener("contextmenu", no);
    return () => {
      document.removeEventListener("fullscreenchange", fullChanged);
      document.removeEventListener("gesturestart", no);
      document.removeEventListener("contextmenu", no);
    };
  });
</script>

{#snippet ground()}
  <WallpaperLayer {wallpaper} width={screen.width} height={screen.height} ground={theme.light ? theme.bg : undefined} />
{/snippet}

<div class="deck" style:background={css(theme.bg)} style:color={css(theme.text)}>
  {@render ground()}
  <div class="safe">
    <!-- svelte-ignore a11y_no_static_element_interactions -->
    <div class="surface" bind:this={surface} bind:clientWidth={width} bind:clientHeight={height} onpointerdown={down} onpointermove={move} onpointerup={up} onpointercancel={up}>
      {#if session && page}
        <div class="canvas" style:width="{screen.width}px" style:height="{screen.height}px" style:transform="scale({view.scale})">
          {#each layers as id (id)}
            <div class="layer" class:top={zoom?.top === id} style={layerStyle(id)} style:background={zoom?.top === id ? css(theme.bg) : undefined} inert={id !== pageId}>
              {#if zoom?.top === id}{@render ground()}{/if}
              <PageView
                {session}
                pageId={id}
                {screen}
                {theme}
                {hasWallpaper}
                ringPage={id === pageId ? ringPage : 0}
                scroll={id === pageId ? (scroll < 0 ? rubberband(scroll, screen.width) : scroll > maxScroll ? maxScroll + rubberband(scroll - maxScroll, screen.width) : scroll) : 0}
                pressed={id === pageId ? pressed : []}
                dial={id === pageId ? dialShown : null}
                onactivate={press}
              />
            </div>
          {/each}
        </div>
      {/if}
    </div>
  </div>

  {#if !session || session.status === "outdated" || (session.status === "connected" && !page) || (away && !page)}
    <div class="message" role="status">
      {#if !session}
        <p>{t("webdeck.no_key")}</p>
      {:else if session.status === "outdated"}
        <p>{t("webdeck.outdated")}</p>
        <button onclick={() => location.reload()}>{t("webdeck.reload")}</button>
      {:else if session.status === "connected"}
        <p>{t("webdeck.empty", { host: session.hostName })}</p>
      {:else}
        <p>{t("webdeck.connecting")}</p>
        <p class="hint">{t("webdeck.connecting.hint")}</p>
      {/if}
    </div>
  {:else if away && !asleep}
    <div class="pill" role="status">{t("webdeck.connecting")}</div>
  {/if}

  {#if canFill && !full && session}
    <button class="fill" style:top="calc(env(safe-area-inset-top) + {(metricsFor(screen.screenClass).barH * view.scale - 32) / 2}px)" aria-label={t("webdeck.fullscreen")} title={t("webdeck.fullscreen")} onclick={() => document.documentElement.requestFullscreen()}>
      <svg viewBox="0 0 16 16" width="16" height="16" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
        <path d="M6 2H2v4M10 2h4v4M14 10v4h-4M2 10v4h4" />
      </svg>
    </button>
  {/if}

  {#if asleep}
    <!-- svelte-ignore a11y_no_static_element_interactions -->
    <div class="off" onpointerdown={wake}></div>
  {/if}
</div>

<style>
  .deck,
  .off {
    position: fixed;
    inset: 0;
    overflow: hidden;
  }
  .safe {
    position: absolute;
    inset: env(safe-area-inset-top) env(safe-area-inset-right) env(safe-area-inset-bottom) env(safe-area-inset-left);
  }
  .surface {
    position: absolute;
    inset: 0;
    touch-action: none;
  }
  .canvas {
    position: absolute;
    left: 0;
    top: 0;
    transform-origin: 0 0;
  }
  .layer {
    position: absolute;
    inset: 0;
    will-change: transform;
  }
  .layer.top {
    overflow: hidden;
  }
  .message {
    position: absolute;
    inset: 0;
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: 12px;
    padding: 32px;
    text-align: center;
    font-size: 20px;
    line-height: 1.35;
    pointer-events: none;
  }
  .message p {
    margin: 0;
    max-width: 30em;
  }
  .message .hint {
    font-size: 15px;
    opacity: 0.65;
  }
  .message button {
    pointer-events: auto;
    padding: 10px 22px;
    border: 0;
    border-radius: 999px;
    font: inherit;
    color: #fff;
    background: #0a84ff;
  }
  .pill {
    position: absolute;
    left: 50%;
    bottom: calc(env(safe-area-inset-bottom) + 16px);
    transform: translateX(-50%);
    padding: 8px 16px;
    border-radius: 999px;
    font-size: 15px;
    white-space: nowrap;
    color: #fff;
    background: rgb(40 40 44 / 0.88);
    pointer-events: none;
  }
  .fill {
    position: absolute;
    right: calc(env(safe-area-inset-right) + 10px);
    display: grid;
    place-items: center;
    width: 32px;
    height: 32px;
    padding: 0;
    border: 0;
    color: inherit;
    opacity: 0.55;
    background: none;
  }
  .off {
    background: #000;
    touch-action: none;
  }
</style>
