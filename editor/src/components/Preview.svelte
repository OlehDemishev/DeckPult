<script lang="ts">
  // The deck as it will look, in its true shape and proportions, and the place to arrange tiles: select, drag to move
  // (the others make way; on a folder it goes inside), drop actions from the list, drag the corner to resize, click an empty cell to add, double-click a folder to open it. Keyboard: arrows move the
  // focus, Alt+arrows move the tile, Alt+Shift+arrows resize it, Enter opens a folder, Delete removes.
  import { css, themeOf } from "../lib/geometry/colors";
  import { type PageGeometry, type TileBox, layoutPage, metricsFor, pageDots, tileRadius, titleLine } from "../lib/geometry/layout";
  import { isCalendar } from "../lib/geometry/calendar";
  import { tick } from "svelte";
  import { actionKind, makeWay } from "../lib/model/commands";
  import { MAX_TILES, type Place, pageMode, placeOf } from "../lib/model/doc";
  import type { Tile } from "../lib/model/types";
  import type { Cargo, Spot } from "../lib/store/carry.svelte";
  import type { Editor } from "../lib/store/editor.svelte";
  import { wallpaperById } from "../lib/wallpapers";
  import TileFace from "./TileFace.svelte";
  import WallpaperLayer from "./WallpaperLayer.svelte";

  let { ed }: { ed: Editor } = $props();

  const theme = $derived(themeOf(ed.device?.light));
  const hasWallpaper = $derived(!!wallpaperById(ed.wallpaper));
  const animClass = $derived.by(() => {
    if (ed.navDir === "none" || ed.transition === "none") return "";
    if (ed.transition === "fade") return "anim-fade";
    if (ed.transition === "zoom") return "anim-zoom";
    return `anim-slide-${ed.navDir}`;
  });

  let stageW = $state(600);
  let stageH = $state(400);
  let root: HTMLDivElement | undefined = $state();

  const screen = $derived(ed.screen!);
  const page = $derived(ed.page!);
  const tiles = $derived<Tile[]>(page.tiles ?? []);
  const geo = $derived<PageGeometry>(
    layoutPage(screen, { mode: pageMode(page), cols: page.cols ?? 0, rows: page.rows ?? 0, tiles: tiles.map(placeOf) }, { ringPage: ed.ringPage }),
  );
  const m = $derived(metricsFor(screen.screenClass));
  const bezel = $derived(Math.max(14, Math.round(Math.min(stageW, stageH) * 0.035)));
  const scale = $derived(Math.min((stageW - 2 * bezel - 48) / screen.width, (stageH - 2 * bezel - 96) / screen.height, 2.4));

  // Carousel: the strip scrolls so that the selected card is in the middle.
  const carouselShift = $derived.by(() => {
    if (geo.mode !== "carousel" || !geo.carousel) return 0;
    const i = Math.max(0, tiles.findIndex((t) => t.keyId === ed.selectedKey));
    return i * (geo.carousel.cardW + geo.carousel.gap);
  });

  // Empty cells of a grid page, for "add a tile here".
  const freeCells = $derived.by(() => {
    if (!geo.grid || !ed.editable) return [];
    const g = geo.grid;
    const taken = new Set<string>();
    for (const b of geo.tiles) for (let c = 0; c < b.colSpan; c++) for (let r = 0; r < b.rowSpan; r++) taken.add(`${placeOf(tiles[b.index]!).col + c},${placeOf(tiles[b.index]!).row + r}`);
    const out: Array<{ col: number; row: number; x: number; y: number; size: number }> = [];
    for (let row = 0; row < g.rows; row++)
      for (let col = 0; col < g.cols; col++)
        if (!taken.has(`${col},${row}`)) out.push({ col, row, x: g.x0 + col * (g.size + g.gap), y: g.y0 + row * (g.size + g.gap), size: g.size });
    return out;
  });

  function boxOf(b: TileBox): TileBox {
    if (geo.mode === "carousel") return { ...b, x: b.x - carouselShift };
    return b;
  }

  function tileName(t: Tile, b: TileBox): string {
    const label = t.label || ed.t("editor.tile.unnamed");
    if (geo.grid) {
      const p = placeOf(t);
      return ed.t("editor.preview.tile_at", { label, col: p.col + 1, row: p.row + 1 });
    }
    return ed.t("editor.preview.tile_nth", { label, n: b.index + 1, count: tiles.length });
  }

  // ---- Dragging -----------------------------------------------------------------------------------------------------
  // Tiles and actions from the list are carried by `ed.carry`; here is what lies under the pointer and how it looks.

  const cargo = $derived(ed.carry.cargo);
  /** The key of the tile in hand while its own page is open. */
  const inHand = $derived(cargo?.from && cargo.from.pageId === page.pageId ? cargo.from.keyId : null);
  /** Edge of one cell and its gap, in deck pixels; on pages without a grid the size of a usual tile. */
  const cell = $derived(geo.grid?.size ?? geo.tiles[0]?.w ?? Math.round(Math.min(screen.width, screen.height) / 3));

  function deckPoint(x: number, y: number): { x: number; y: number } {
    const r = root!.getBoundingClientRect();
    return { x: (x - r.left) / scale, y: (y - r.top) / scale };
  }

  function cargoSize(c: Cargo): { w: number; h: number } {
    const g = geo.grid;
    const b = c.from && inHand ? geo.tiles.find((o) => tiles[o.index]?.keyId === inHand) : undefined;
    if (b) return { w: b.w, h: b.h };
    if (!g) return { w: cell, h: cell };
    return { w: c.colSpan * g.size + (c.colSpan - 1) * g.gap, h: c.rowSpan * g.size + (c.rowSpan - 1) * g.gap };
  }

  /** Where the carried tile floats, in window pixels. */
  const ghost = $derived.by(() => {
    if (!cargo) return null;
    const { w, h } = cargoSize(cargo);
    return { x: ed.carry.x - cargo.gripX * w * scale, y: ed.carry.y - cargo.gripY * h * scale, w, h };
  });

  function take(e: PointerEvent, t: Tile, b: TileBox): Cargo {
    const p = deckPoint(e.clientX, e.clientY);
    const place = placeOf(t);
    const box = boxOf(b);
    return {
      tile: t, binding: ed.hostBinding(page.pageId ?? "", t.keyId ?? ""), index: b.index, colSpan: place.colSpan, rowSpan: place.rowSpan,
      gripX: (p.x - box.x) / box.w, gripY: (p.y - box.y) / box.h, from: { pageId: page.pageId ?? "", keyId: t.keyId ?? "" },
    };
  }

  function spotAt(x: number, y: number, c: Cargo): Spot | null {
    const p = deckPoint(x, y);
    if (p.x < 0 || p.y < 0 || p.x > screen.width || p.y > screen.height) return null;
    const own = c.from?.pageId === page.pageId ? c.from?.keyId : undefined;
    for (const b of geo.tiles) {
      const t = tiles[b.index]!;
      if (t.keyId === own) continue;
      const box = boxOf(b);
      const inset = (d: number) => p.x >= box.x + box.w * d && p.x <= box.x + box.w * (1 - d) && p.y >= box.y + box.h * d && p.y <= box.y + box.h * (1 - d);
      // Into a folder: its middle. Over its rim a tile lands beside it.
      if (t.targetPageId && inset(c.item ? 0 : 0.2)) return { kind: "folder", keyId: t.keyId ?? "", pageId: t.targetPageId, ok: ed.canDropOnPage(c, t.targetPageId) };
      if (c.item && inset(0)) return { kind: "replace", keyId: t.keyId ?? "", ok: ed.isEditable(t) };
    }
    const size = cargoSize(c);
    const left = p.x - c.gripX * size.w;
    const top = p.y - c.gripY * size.h;
    const g = geo.grid;
    if (g) {
      const clamp = (v: number, max: number) => Math.max(0, Math.min(max, Math.round(v)));
      const col = clamp((left - g.x0) / (g.size + g.gap), g.cols - c.colSpan);
      const row = clamp((top - g.y0) / (g.size + g.gap), g.rows - c.rowSpan);
      const ok = (own !== undefined || tiles.length < MAX_TILES) && makeWay(page, g, { col, row, colSpan: c.colSpan, rowSpan: c.rowSpan }, own) !== null;
      return { kind: "cell", col, row, ok };
    }
    let index = tiles.length;
    let bestD = Infinity;
    for (const b of geo.tiles) {
      const box = boxOf(b);
      const dist = Math.hypot(box.x + box.w / 2 - left - size.w / 2, box.y + box.h / 2 - top - size.h / 2);
      if (dist < bestD) (bestD = dist), (index = b.index);
    }
    return { kind: "index", index, ok: own !== undefined || tiles.length < MAX_TILES };
  }

  $effect(() => {
    ed.carry.surface = spotAt;
    ed.carry.settle = settle;
    return () => {
      ed.carry.surface = null;
      ed.carry.settle = null;
    };
  });

  // The other tiles make way once the pointer rests a moment, so that crossing the page does not stir it up.
  const MAKE_WAY_MS = 130;
  let ways = $state.raw<ReadonlyMap<string, { col: number; row: number }>>(new Map());
  $effect(() => {
    const c = ed.carry.cargo;
    const spot = ed.carry.spot;
    if (!c || !geo.grid) {
      ways = new Map();
      return;
    }
    const next = spot?.kind === "cell" && spot.ok ? makeWay(page, geo.grid, { col: spot.col, row: spot.row, colSpan: c.colSpan, rowSpan: c.rowSpan }, inHand ?? undefined) : null;
    const timer = setTimeout(() => (ways = next ?? new Map()), MAKE_WAY_MS);
    return () => clearTimeout(timer);
  });

  function shift(t: Tile): string {
    const to = cargo ? ways.get(t.keyId ?? "") : undefined;
    if (!to || !geo.grid) return "none";
    const p = placeOf(t);
    const step = geo.grid.size + geo.grid.gap;
    return `translate(${(to.col - p.col) * step}px, ${(to.row - p.row) * step}px)`;
  }

  /** Lets every tile glide from where it is seen now to where the coming change puts it. */
  function settle() {
    if (!root || matchMedia("(prefers-reduced-motion: reduce)").matches) return;
    const page0 = page.pageId;
    const seen = new Map<string, { x: number; y: number }>();
    for (const el of root.querySelectorAll<HTMLElement>("[data-key]")) {
      const r = el.getBoundingClientRect();
      seen.set(el.dataset.key!, { x: r.left, y: r.top });
    }
    const flying = ghost && { x: ghost.x, y: ghost.y };
    if (flying && inHand) seen.set(inHand, flying);
    void tick().then(() => {
      if (!root || page.pageId !== page0) return;
      for (const el of root.querySelectorAll<HTMLElement>("[data-key]")) {
        // A tile that was not here before came with the pointer.
        const from = seen.get(el.dataset.key!) ?? flying;
        const wrap = el.parentElement;
        if (!from || !wrap?.animate) continue;
        const r = el.getBoundingClientRect();
        const dx = (from.x - r.left) / scale;
        const dy = (from.y - r.top) / scale;
        if (Math.hypot(dx, dy) < 1) continue;
        wrap.animate([{ transform: `translate(${dx}px, ${dy}px)` }, { transform: "none" }], { duration: 280, easing: "cubic-bezier(0.22, 1, 0.36, 1)" });
      }
    });
  }

  const dropPreview = $derived.by(() => {
    const g = geo.grid;
    if (!g) return null;
    const at = resizing ? { ...resizing.to, ok: resizing.ok } : cargo && ed.carry.spot?.kind === "cell" ? { ...ed.carry.spot, colSpan: cargo.colSpan, rowSpan: cargo.rowSpan } : null;
    if (!at) return null;
    return {
      x: g.x0 + at.col * (g.size + g.gap),
      y: g.y0 + at.row * (g.size + g.gap),
      w: at.colSpan * g.size + (at.colSpan - 1) * g.gap,
      h: at.rowSpan * g.size + (at.rowSpan - 1) * g.gap,
      ok: at.ok,
    };
  });

  // The corner of the selected tile.
  let resizing = $state<{ key: string; x: number; y: number; to: Place; ok: boolean } | null>(null);

  function startResize(e: PointerEvent, t: Tile) {
    if (e.button !== 0 || !ed.editable) return;
    e.stopPropagation();
    (e.currentTarget as HTMLElement).setPointerCapture(e.pointerId);
    resizing = { key: t.keyId ?? "", ...deckPoint(e.clientX, e.clientY), to: placeOf(t), ok: true };
  }

  function moveResize(e: PointerEvent, t: Tile) {
    const g = geo.grid;
    if (!resizing || !g) return;
    const at = deckPoint(e.clientX, e.clientY);
    const p = placeOf(t);
    const span = (n: number, d: number) => Math.max(1, Math.min(2, n + Math.round(d / (g.size + g.gap))));
    const to = { ...p, colSpan: span(p.colSpan, at.x - resizing.x), rowSpan: span(p.rowSpan, at.y - resizing.y) };
    resizing = { ...resizing, to, ok: makeWay(page, g, to, resizing.key) !== null };
  }

  function endResize() {
    const r = resizing;
    if (!r) return;
    if (r.ok) settle();
    resizing = null;
    if (r.ok) ed.resize(r.key, r.to.colSpan, r.to.rowSpan);
  }

  // ---- Keyboard -----------------------------------------------------------------------------------------------------

  function onTileKey(e: KeyboardEvent, t: Tile) {
    const key = t.keyId ?? "";
    const arrows: Record<string, [number, number]> = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] };
    const dir = arrows[e.key];
    if (dir && e.altKey && ed.editable) {
      e.preventDefault();
      ed.select(key);
      if (e.shiftKey && geo.grid) {
        const p = placeOf(t);
        ed.resize(key, Math.max(1, Math.min(2, p.colSpan + dir[0])), Math.max(1, Math.min(2, p.rowSpan + dir[1])));
      } else ed.moveSelected(dir[0], dir[1]);
      queueMicrotask(() => focusTile(key));
      return;
    }
    if (dir) {
      e.preventDefault();
      focusNeighbour(t, dir);
      return;
    }
    if (e.key === "Enter" && (actionKind(t) === "folder" || actionKind(t) === "back")) {
      e.preventDefault();
      ed.openFolder(t);
    }
  }

  function focusTile(key: string) {
    root?.querySelector<HTMLElement>(`[data-key="${CSS.escape(key)}"]`)?.focus();
  }

  function focusNeighbour(t: Tile, [dc, dr]: [number, number]) {
    if (!geo.grid) {
      const i = tiles.indexOf(t) + (dc || dr);
      const next = tiles[Math.max(0, Math.min(tiles.length - 1, i))];
      if (next?.keyId) {
        ed.select(next.keyId);
        queueMicrotask(() => focusTile(next.keyId!));
      }
      return;
    }
    const p = placeOf(t);
    let col = dc > 0 ? p.col + p.colSpan : p.col + dc;
    let row = dr > 0 ? p.row + p.rowSpan : p.row + dr;
    while (col >= 0 && row >= 0 && col < geo.grid.cols && row < geo.grid.rows) {
      const hit = tiles.find((o) => {
        const q = placeOf(o);
        return col >= q.col && col < q.col + q.colSpan && row >= q.row && row < q.row + q.rowSpan;
      });
      if (hit?.keyId) {
        ed.select(hit.keyId);
        queueMicrotask(() => focusTile(hit.keyId!));
        return;
      }
      const cell = root?.querySelector<HTMLElement>(`[data-cell="${col},${row}"]`);
      if (cell) {
        cell.focus();
        return;
      }
      col += dc;
      row += dr;
    }
  }

  function onCellKey(e: KeyboardEvent, col: number, row: number) {
    const arrows: Record<string, [number, number]> = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] };
    const dir = arrows[e.key];
    if (!dir) return;
    e.preventDefault();
    focusNeighbour({ col, row, colSpan: 1, rowSpan: 1 } as Tile, dir);
  }
</script>

<div class="stage" bind:clientWidth={stageW} bind:clientHeight={stageH}>
  <div
    class="device"
    class:round={screen.round}
    style:padding="{bezel}px"
    style:border-radius={screen.round ? "50%" : `${bezel + 6}px`}
  >
    <div
      class="screen"
      class:round={screen.round}
      style:--deck-bg={css(theme.bg)}
      style:width="{screen.width * scale}px"
      style:height="{screen.height * scale}px"
      style:background={css(theme.bg)}
    >
      <WallpaperLayer wallpaper={ed.wallpaper} width={screen.width} height={screen.height} ground={theme.light ? theme.bg : undefined} />
      <div
        class="canvas"
        bind:this={root}
        style:width="{screen.width}px"
        style:height="{screen.height}px"
        style:transform="scale({scale})"
        role="group"
        aria-label={ed.t("editor.preview.label", { page: page.name ?? "" })}
      >
        {#key ed.navSeq}
        <div class="page-layer {animClass}">
        {#if geo.statusBar}
          {@const sb = geo.statusBar}
          <div
            class="title"
            style:left="{sb.title.x}px"
            style:top="{sb.title.y}px"
            style:width="{sb.title.w}px"
            style:height="{sb.title.h}px"
            style:font-size="{m.title}px"
            style:line-height="{sb.title.h}px"
            style:color={css(theme.text)}
          >
            {titleLine(screen, page.name ?? "", sb.title.w)}
          </div>
          {#each pageDots(screen, page.name ?? "", sb, ed.pageIndex, ed.doc?.pages.length ?? 0) as d (d.x)}
            <span
              class="page-dot"
              style:left="{d.x}px"
              style:top="{d.y}px"
              style:width="{d.w}px"
              style:height="{d.h}px"
              style:background={css(d.current ? theme.text : theme.dot)}
            ></span>
          {/each}
        {/if}

        {#if geo.ring}
          {@const r = geo.ring}
          <div class="ring-centre" style:left="{r.centre.x}px" style:top="{r.centre.y}px" style:width="{r.centre.w}px" style:height="{r.centre.h}px" style:gap="{m.gap}px">
            <div class="title" style:position="static" style:width="{r.nameWidth}px" style:font-size="{m.title}px" style:color={css(theme.text)} style:text-align="center">
              {titleLine(screen, page.name ?? "", r.nameWidth)}
            </div>
            {#if r.rings > 1}
              <div class="dots" style:gap="{m.gap}px">
                {#each Array.from({ length: Math.min(8, r.rings) }, (_, i) => i) as i (i)}
                  <button
                    class="dot"
                    style:width="{m.gap}px"
                    style:height="{m.gap}px"
                    style:background={css(i === r.ringPage ? theme.text : theme.muted)}
                    aria-label={ed.t("editor.preview.ring_page", { n: i + 1, count: r.rings })}
                    aria-current={i === r.ringPage}
                    onclick={() => (ed.ringPage = i)}
                  ></button>
                {/each}
              </div>
            {/if}
          </div>
        {/if}

        {#if geo.carousel}
          <div class="strip-bounds" style:top="{geo.carousel.top}px" style:height="{geo.carousel.height}px"></div>
        {/if}

        {#each freeCells as c (`${c.col},${c.row}`)}
          <button
            class="cell"
            data-cell="{c.col},{c.row}"
            style:left="{c.x}px"
            style:top="{c.y}px"
            style:width="{c.size}px"
            style:height="{c.size}px"
            style:border-radius="{tileRadius(screen, c.size)}px"
            aria-label={ed.t("editor.preview.add_at", { col: c.col + 1, row: c.row + 1 })}
            onclick={() => ed.addTile({ col: c.col, row: c.row, colSpan: 1, rowSpan: 1 })}
            onkeydown={(e) => onCellKey(e, c.col, c.row)}
          >
            <span style:font-size="{Math.max(14, c.size / 4)}px">+</span>
          </button>
        {/each}

        {#if dropPreview}
          <div
            class="drop"
            class:bad={!dropPreview.ok}
            style:left="{dropPreview.x}px"
            style:top="{dropPreview.y}px"
            style:width="{dropPreview.w}px"
            style:height="{dropPreview.h}px"
            style:border-radius="{tileRadius(screen, Math.min(dropPreview.w, dropPreview.h))}px"
          ></div>
        {/if}

        {#each geo.tiles as b (tiles[b.index]?.keyId ?? b.index)}
          {@const t = tiles[b.index]!}
          {@const bx = boxOf(b)}
          {@const selected = t.keyId === ed.selectedKey}
          {@const spot = ed.carry.spot}
          <div
            class="tile-wrap"
            class:carrying={!!cargo}
            class:in-hand={inHand === t.keyId}
            class:target={!!spot?.ok && ((spot.kind === "index" && spot.index === b.index && inHand !== t.keyId) || (spot.kind === "replace" && spot.keyId === t.keyId))}
            class:into={!!spot?.ok && spot.kind === "folder" && spot.keyId === t.keyId}
            style:transform={shift(t)}
          >
            <TileFace {ed} {screen} box={bx} tile={t} {theme} calendar={isCalendar(ed.hostBinding(page.pageId ?? "", t.keyId ?? ""))} live={ed.liveTile(page.pageId ?? "", t.keyId ?? "")} held={selected && !!t.toggleOn} on={selected && ed.showOnState} {hasWallpaper} />
            <button
              class="hit"
              class:selected
              class:locked={!ed.isEditable(t)}
              class:circle={b.circle}
              data-key={t.keyId}
              style:left="{bx.x}px"
              style:top="{bx.y}px"
              style:width="{bx.w}px"
              style:height="{bx.h}px"
              style:border-radius={b.circle ? "50%" : `${tileRadius(screen, Math.min(bx.w, bx.h))}px`}
              aria-label={tileName(t, b)}
              aria-pressed={selected}
              onpointerdown={(e) => ed.carry.arm(e, () => take(e, t, b))}
              onclick={() => !ed.carry.justDropped && ed.select(t.keyId ?? null)}
              ondblclick={() => {
                const k = actionKind(t);
                if (k === "folder" || k === "back") ed.openFolder(t);
              }}
              onkeydown={(e) => onTileKey(e, t)}
            >
              {#if !ed.isEditable(t)}
                <span class="lock" title={ed.t("editor.tile.locked_short")}>
                  <svg viewBox="0 0 16 16" width="12" height="12" aria-hidden="true"
                    ><path fill="currentColor" d="M5 7V5a3 3 0 0 1 6 0v2h.5A1.5 1.5 0 0 1 13 8.5v5A1.5 1.5 0 0 1 11.5 15h-7A1.5 1.5 0 0 1 3 13.5v-5A1.5 1.5 0 0 1 4.5 7H5Zm1.5 0h3V5a1.5 1.5 0 0 0-3 0v2Z" /></svg
                  >
                </span>
              {/if}
            </button>
            {#if selected && geo.grid && ed.editable && !cargo}
              <span
                class="handle"
                role="slider"
                tabindex="-1"
                aria-label={ed.t("editor.preview.resize")}
                aria-valuetext="{b.colSpan}×{b.rowSpan}"
                aria-valuenow={b.colSpan * 10 + b.rowSpan}
                style:left="{bx.x + bx.w}px"
                style:top="{bx.y + bx.h}px"
                style:transform="translate(-50%, -50%) scale({1 / scale})"
                onpointerdown={(e) => startResize(e, t)}
                onpointermove={(e) => moveResize(e, t)}
                onpointerup={endResize}
                onpointercancel={() => (resizing = null)}
              ></span>
            {/if}
          </div>
        {/each}

        {#if geo.mode === "single" && tiles.length === 0 && ed.editable}
          <button class="cell big" style:inset="{m.barH}px {m.pad}px {m.pad}px" onclick={() => ed.addTile()} aria-label={ed.t("editor.tile.add")}>
            <span>+</span>
          </button>
        {/if}
        </div>
        {/key}
      </div>
    </div>
  </div>
</div>

{#if cargo && ghost}
  <div class="ghost" class:over={!!ed.carry.spot?.ok} style:left="{ghost.x}px" style:top="{ghost.y}px" style:width="{ghost.w}px" style:height="{ghost.h}px" style:transform="scale({scale})" aria-hidden="true">
    <TileFace
      {ed}
      {screen}
      box={{ index: cargo.index, x: 0, y: 0, w: ghost.w, h: ghost.h, colSpan: cargo.colSpan, rowSpan: cargo.rowSpan, circle: geo.mode === "ring", shrunk: false }}
      tile={cargo.tile}
      {theme}
      calendar={isCalendar(cargo.binding)}
      live={cargo.from ? ed.liveTile(cargo.from.pageId, cargo.from.keyId) : null}
    />
  </div>
{/if}

<style>
  .stage {
    position: relative;
    flex: 1;
    min-height: 0;
    display: grid;
    place-items: center;
    background-color: var(--stage);
    background-image:
      radial-gradient(circle at 50% 38%, var(--stage-glow), transparent 62%),
      radial-gradient(var(--stage-dot) 1px, transparent 1px);
    background-size:
      100% 100%,
      18px 18px;
    overflow: hidden;
  }
  .device {
    background: linear-gradient(160deg, color-mix(in srgb, var(--bezel), #fff 12%), var(--bezel));
    border: 1px solid rgb(255 255 255 / 0.11);
    box-shadow:
      0 1px 0 rgb(255 255 255 / 0.08) inset,
      0 26px 64px -18px rgb(0 0 0 / 0.68),
      0 6px 16px rgb(0 0 0 / 0.35);
    transition: border-radius 220ms var(--ease);
  }
  .screen {
    position: relative;
    overflow: hidden;
    border-radius: 5px;
    box-shadow: 0 0 0 1px rgb(255 255 255 / 0.06);
  }
  .screen.round {
    border-radius: 50%;
  }
  .canvas {
    position: absolute;
    left: 0;
    top: 0;
    transform-origin: 0 0;
  }
  .page-layer {
    position: absolute;
    inset: 0;
    will-change: transform, opacity;
  }
  .page-layer.anim-slide-left {
    animation: deck-slide-left 200ms cubic-bezier(0.23, 1, 0.32, 1) both;
  }
  .page-layer.anim-slide-right {
    animation: deck-slide-right 200ms cubic-bezier(0.23, 1, 0.32, 1) both;
  }
  .page-layer.anim-slide-up {
    animation: deck-slide-up 200ms cubic-bezier(0.23, 1, 0.32, 1) both;
  }
  .page-layer.anim-slide-down {
    animation: deck-slide-down 200ms cubic-bezier(0.23, 1, 0.32, 1) both;
  }
  .page-layer.anim-fade {
    animation: deck-fade 180ms cubic-bezier(0.23, 1, 0.32, 1) both;
  }
  .page-layer.anim-zoom {
    animation: deck-zoom 210ms cubic-bezier(0.23, 1, 0.32, 1) both;
  }
  @keyframes deck-slide-left {
    from {
      opacity: 0.15;
      transform: translate3d(28px, 0, 0);
    }
    to {
      opacity: 1;
      transform: translate3d(0, 0, 0);
    }
  }
  @keyframes deck-slide-right {
    from {
      opacity: 0.15;
      transform: translate3d(-28px, 0, 0);
    }
    to {
      opacity: 1;
      transform: translate3d(0, 0, 0);
    }
  }
  @keyframes deck-slide-up {
    from {
      opacity: 0.15;
      transform: translate3d(0, 24px, 0);
    }
    to {
      opacity: 1;
      transform: translate3d(0, 0, 0);
    }
  }
  @keyframes deck-slide-down {
    from {
      opacity: 0.15;
      transform: translate3d(0, -24px, 0);
    }
    to {
      opacity: 1;
      transform: translate3d(0, 0, 0);
    }
  }
  @keyframes deck-fade {
    from {
      opacity: 0;
    }
    to {
      opacity: 1;
    }
  }
  @keyframes deck-zoom {
    from {
      opacity: 0;
      transform: scale(0.95) translate3d(0, 12px, 0);
    }
    to {
      opacity: 1;
      transform: scale(1) translate3d(0, 0, 0);
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .page-layer.anim-slide-left,
    .page-layer.anim-slide-right,
    .page-layer.anim-slide-up,
    .page-layer.anim-slide-down,
    .page-layer.anim-zoom {
      animation: deck-fade 120ms linear both;
    }
  }
  .title {
    position: absolute;
    font-family: "Deck Text";
    font-weight: 600;
    white-space: pre;
    overflow: hidden;
  }
  .page-dot {
    position: absolute;
    border-radius: 999px;
  }
  .ring-centre {
    position: absolute;
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    border-radius: 50%;
  }
  .dots {
    display: flex;
  }
  .dot {
    padding: 0;
    border: 0;
    border-radius: 50%;
  }
  .cell {
    position: absolute;
    display: grid;
    place-items: center;
    padding: 0;
    border: 1.5px dashed rgb(125 137 148 / 0.35);
    background: transparent;
    color: rgb(125 137 148 / 0.55);
    font-weight: 300;
    transition:
      border-color 140ms var(--ease),
      background-color 140ms var(--ease),
      color 140ms var(--ease);
  }
  .cell.big {
    border-radius: 12px;
  }
  .cell:hover,
  .cell:focus-visible {
    border-color: rgb(76 154 255 / 0.9);
    background: rgb(76 154 255 / 0.08);
    color: #8fbcff;
    outline: none;
  }
  .tile-wrap {
    position: absolute;
    inset: 0;
    pointer-events: none;
  }
  .tile-wrap > :global(*) {
    pointer-events: auto;
  }
  .tile-wrap.carrying {
    transition: transform 260ms cubic-bezier(0.22, 1, 0.36, 1);
  }
  .tile-wrap.in-hand {
    opacity: 0;
  }
  .tile-wrap.into :global(.tile) {
    outline: 3px solid rgb(76 154 255 / 0.9) !important;
    transform: scale(1.07);
  }
  .tile-wrap :global(.tile) {
    transition: transform 180ms cubic-bezier(0.22, 1, 0.36, 1);
  }
  .ghost {
    position: fixed;
    z-index: 50;
    pointer-events: none;
    transform-origin: 0 0;
    opacity: 0.8;
    filter: drop-shadow(0 10px 16px rgb(0 0 0 / 0.45));
  }
  .ghost.over {
    opacity: 0.96;
  }
  :global(html.carrying),
  :global(html.carrying *) {
    cursor: grabbing !important;
    user-select: none;
    -webkit-user-select: none;
  }
  @media (prefers-reduced-motion: reduce) {
    .tile-wrap.carrying,
    .tile-wrap :global(.tile) {
      transition: none;
    }
  }
  .tile-wrap.target :global(.tile) {
    outline: 3px solid rgb(76 154 255 / 0.9) !important;
  }
  .hit {
    position: absolute;
    padding: 0;
    border: 0;
    background: transparent;
    cursor: grab;
    touch-action: none;
    transition: box-shadow 140ms var(--ease);
  }
  .hit:hover {
    box-shadow: 0 0 0 2px rgb(255 255 255 / 0.25);
  }
  .hit:focus-visible {
    outline: none;
    box-shadow: 0 0 0 3px rgb(76 154 255 / 0.6);
  }
  .hit.selected {
    box-shadow:
      0 0 0 3px var(--deck-bg),
      0 0 0 6px #4c9aff;
  }
  .lock {
    position: absolute;
    right: 6%;
    top: 6%;
    display: grid;
    place-items: center;
    width: 22px;
    height: 22px;
    border-radius: 50%;
    background: rgb(15 19 24 / 0.75);
    color: #cfd6dd;
  }
  .circle .lock {
    right: 50%;
    top: 4%;
    transform: translateX(50%);
  }
  .handle {
    position: absolute;
    z-index: 6;
    width: 16px;
    height: 16px;
    border-radius: 50%;
    background: #4c9aff;
    border: 3px solid #0d0f12;
    cursor: nwse-resize;
    touch-action: none;
  }
  .drop {
    position: absolute;
    z-index: 1;
    border: 2px dashed #4c9aff;
    background: rgb(76 154 255 / 0.14);
    transition:
      left 90ms var(--ease),
      top 90ms var(--ease),
      width 90ms var(--ease),
      height 90ms var(--ease);
  }
  .drop.bad {
    border-color: #ff6b6b;
    background: rgb(255 107 107 / 0.12);
  }
</style>
