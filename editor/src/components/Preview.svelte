<script lang="ts">
  // The deck as it will look, in its true shape and proportions, and the place to arrange tiles: select, drag to move,
  // drag the corner to resize, click an empty cell to add, double-click a folder to open it. Keyboard: arrows move the
  // focus, Alt+arrows move the tile, Alt+Shift+arrows resize it, Enter opens a folder, Delete removes.
  import { css, DECK_BG, MUTED, TEXT_LIGHT } from "../lib/geometry/colors";
  import { type Link, type PageGeometry, type TileBox, layoutPage, metricsFor, titleLine } from "../lib/geometry/layout";
  import { dropKind } from "../lib/model/commands";
  import { actionKind } from "../lib/model/commands";
  import { pageMode, placeOf } from "../lib/model/doc";
  import type { Tile } from "../lib/model/types";
  import type { Editor } from "../lib/store/editor.svelte";
  import { wallpaperById } from "../lib/wallpapers";
  import TileFace from "./TileFace.svelte";
  import WallpaperLayer from "./WallpaperLayer.svelte";

  let { ed }: { ed: Editor } = $props();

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
  const links = $derived.by<Link[]>(() => {
    const d = ed.device;
    if (!d) return [];
    const out: Link[] = [];
    if (d.usbHid || d.link === "usb") out.push("usb");
    if (d.ble) out.push("bluetooth");
    if (d.wifi) out.push("wifi");
    return out;
  });
  const geo = $derived<PageGeometry>(
    layoutPage(screen, { mode: pageMode(page), cols: page.cols ?? 0, rows: page.rows ?? 0, tiles: tiles.map(placeOf) }, { ringPage: ed.ringPage, links }),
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

  type Drag = {
    key: string;
    kind: "move" | "resize";
    startX: number;
    startY: number;
    dx: number;
    dy: number;
    moved: boolean;
    pointer: number;
  };
  let drag = $state<Drag | null>(null);

  function deckPoint(e: PointerEvent): { x: number; y: number } {
    const r = root!.getBoundingClientRect();
    return { x: (e.clientX - r.left) / scale, y: (e.clientY - r.top) / scale };
  }

  function startDrag(e: PointerEvent, key: string, kind: Drag["kind"]) {
    if (e.button !== 0 || !ed.editable) return;
    const t = tiles.find((x) => x.keyId === key);
    if (!t) return;
    ed.select(key);
    (e.currentTarget as HTMLElement).setPointerCapture(e.pointerId);
    const p = deckPoint(e);
    drag = { key, kind, startX: p.x, startY: p.y, dx: 0, dy: 0, moved: false, pointer: e.pointerId };
    e.stopPropagation();
  }

  function moveDrag(e: PointerEvent) {
    if (!drag || e.pointerId !== drag.pointer) return;
    const p = deckPoint(e);
    const dx = p.x - drag.startX;
    const dy = p.y - drag.startY;
    drag = { ...drag, dx, dy, moved: drag.moved || Math.hypot(dx, dy) * scale > 4 };
  }

  function endDrag(e: PointerEvent) {
    if (!drag || e.pointerId !== drag.pointer) return;
    const d = drag;
    drag = null;
    if (!d.moved) return;
    if (d.kind === "resize") {
      const r = resizeTarget(d);
      if (r && r.ok) ed.resize(d.key, r.colSpan, r.rowSpan);
      return;
    }
    if (geo.grid) {
      const target = moveTarget(d);
      if (target && target.kind !== "invalid") ed.moveTo(d.key, target.col, target.row);
    } else {
      const index = orderTarget(d);
      if (index !== null) ed.reorder(d.key, index);
    }
  }

  function cancelDrag() {
    drag = null;
  }

  function moveTarget(d: Drag) {
    const g = geo.grid;
    const t = tiles.find((x) => x.keyId === d.key);
    if (!g || !t) return null;
    const p = placeOf(t);
    const col = Math.max(0, Math.min(g.cols - p.colSpan, p.col + Math.round(d.dx / (g.size + g.gap))));
    const row = Math.max(0, Math.min(g.rows - p.rowSpan, p.row + Math.round(d.dy / (g.size + g.gap))));
    if (col === p.col && row === p.row) return { col, row, colSpan: p.colSpan, rowSpan: p.rowSpan, kind: "same" as const };
    return { col, row, colSpan: p.colSpan, rowSpan: p.rowSpan, kind: dropKind(page, d.key, col, row, ed.grid) };
  }

  function resizeTarget(d: Drag) {
    const g = geo.grid;
    const t = tiles.find((x) => x.keyId === d.key);
    if (!g || !t) return null;
    const p = placeOf(t);
    const colSpan = Math.max(1, Math.min(2, p.colSpan + Math.round(d.dx / (g.size + g.gap))));
    const rowSpan = Math.max(1, Math.min(2, p.rowSpan + Math.round(d.dy / (g.size + g.gap))));
    const target = { col: p.col, row: p.row, colSpan, rowSpan };
    const inside = p.col + colSpan <= g.cols && p.row + rowSpan <= g.rows;
    const free = !tiles.some((o) => {
      if (o.keyId === d.key) return false;
      const q = placeOf(o);
      return target.col < q.col + q.colSpan && q.col < target.col + colSpan && target.row < q.row + q.rowSpan && q.row < target.row + rowSpan;
    });
    return { ...target, ok: inside && free };
  }

  function orderTarget(d: Drag): number | null {
    const from = tiles.findIndex((t) => t.keyId === d.key);
    const b = geo.tiles.find((x) => x.index === from);
    if (!b) return null;
    const cx = boxOf(b).x + b.w / 2 + d.dx;
    const cy = b.y + b.h / 2 + d.dy;
    let best: number | null = null;
    let bestD = Infinity;
    for (const o of geo.tiles) {
      const ob = boxOf(o);
      const dist = Math.hypot(ob.x + ob.w / 2 - cx, ob.y + ob.h / 2 - cy);
      if (dist < bestD) (bestD = dist), (best = o.index);
    }
    return best !== null && best !== from && bestD < (b.w * 0.75) ? best : null;
  }

  const dropPreview = $derived.by(() => {
    if (!drag?.moved || !geo.grid) return null;
    const g = geo.grid;
    const r = drag.kind === "resize" ? resizeTarget(drag) : moveTarget(drag);
    if (!r) return null;
    const ok = "ok" in r ? r.ok : r.kind !== "invalid";
    return {
      x: g.x0 + r.col * (g.size + g.gap),
      y: g.y0 + r.row * (g.size + g.gap),
      w: r.colSpan * g.size + (r.colSpan - 1) * g.gap,
      h: r.rowSpan * g.size + (r.rowSpan - 1) * g.gap,
      ok,
      swap: "kind" in r && r.kind === "swap",
    };
  });
  const orderDrop = $derived(drag?.moved && !geo.grid ? orderTarget(drag) : null);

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

  const statusSymbols: Record<Link, { glyph: string; brand: boolean }> = {
    usb: { glyph: "\uf287", brand: true },
    bluetooth: { glyph: "\uf293", brand: true },
    wifi: { glyph: "\uf1eb", brand: false },
  };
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
      style:width="{screen.width * scale}px"
      style:height="{screen.height * scale}px"
      style:background={css(DECK_BG)}
    >
      <WallpaperLayer wallpaper={ed.wallpaper} width={screen.width} height={screen.height} />
      <div
        class="canvas"
        bind:this={root}
        style:width="{screen.width}px"
        style:height="{screen.height}px"
        style:transform="scale({scale})"
        role="group"
        aria-label={ed.t("editor.preview.label", { page: page.name ?? "" })}
        onpointermove={moveDrag}
        onpointerup={endDrag}
        onpointercancel={cancelDrag}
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
            style:color={css(TEXT_LIGHT)}
          >
            {titleLine(screen, page.name ?? "", sb.title.w)}
          </div>
          <div class="status-icons" style:left="{sb.icons.x}px" style:top="{sb.icons.y}px" style:gap="{Math.trunc(m.status.line / 2)}px">
            {#each links as l (l)}
              <span
                class="sym"
                class:brand={statusSymbols[l].brand}
                style:font-size="{m.status.line === 16 ? 14 : 20}px"
                style:line-height="{m.status.line}px"
                style:width="{m.status[l]}px"
                style:color={css(TEXT_LIGHT)}>{statusSymbols[l].glyph}</span
              >
            {/each}
          </div>
        {/if}

        {#if geo.ring}
          {@const r = geo.ring}
          <div class="ring-centre" style:left="{r.centre.x}px" style:top="{r.centre.y}px" style:width="{r.centre.w}px" style:height="{r.centre.h}px" style:gap="{m.gap}px">
            <div class="title" style:position="static" style:width="{r.nameWidth}px" style:font-size="{m.title}px" style:color={css(TEXT_LIGHT)} style:text-align="center">
              {titleLine(screen, page.name ?? "", r.nameWidth)}
            </div>
            {#if r.rings > 1}
              <div class="dots" style:gap="{m.gap}px">
                {#each Array.from({ length: Math.min(8, r.rings) }, (_, i) => i) as i (i)}
                  <button
                    class="dot"
                    style:width="{m.gap}px"
                    style:height="{m.gap}px"
                    style:background={css(i === r.ringPage ? TEXT_LIGHT : MUTED)}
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
            style:border-radius="{Math.trunc(c.size / 8)}px"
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
            class:swap={dropPreview.swap}
            style:left="{dropPreview.x}px"
            style:top="{dropPreview.y}px"
            style:width="{dropPreview.w}px"
            style:height="{dropPreview.h}px"
            style:border-radius="{Math.trunc(Math.min(dropPreview.w, dropPreview.h) / 8)}px"
          ></div>
        {/if}

        {#each geo.tiles as b (tiles[b.index]?.keyId ?? b.index)}
          {@const t = tiles[b.index]!}
          {@const bx = boxOf(b)}
          {@const selected = t.keyId === ed.selectedKey}
          {@const dragging = !!drag && drag.key === t.keyId && drag.moved && drag.kind === "move"}
          <div
            class="tile-wrap"
            class:dragging
            class:target={orderDrop === b.index}
            style:transform={dragging && drag ? `translate(${drag.dx}px, ${drag.dy}px)` : "none"}
          >
            <TileFace {ed} {screen} box={bx} tile={t} on={selected && ed.showOnState} {hasWallpaper} />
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
              style:border-radius={b.circle ? "50%" : `${Math.trunc(Math.min(bx.w, bx.h) / 8)}px`}
              aria-label={tileName(t, b)}
              aria-pressed={selected}
              onpointerdown={(e) => startDrag(e, t.keyId ?? "", "move")}
              onclick={() => ed.select(t.keyId ?? null)}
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
            {#if selected && geo.grid && ed.editable && !dragging}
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
                onpointerdown={(e) => startDrag(e, t.keyId ?? "", "resize")}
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
    font-family: "Deck Montserrat";
    font-weight: 500;
    white-space: pre;
    overflow: hidden;
  }
  .status-icons {
    position: absolute;
    display: flex;
  }
  .sym {
    font-family: "Deck Symbols";
    font-weight: 900;
    text-align: center;
  }
  .sym.brand {
    font-family: "Deck Brands";
    font-weight: 400;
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
    display: contents;
  }
  .tile-wrap.dragging {
    display: block;
    position: absolute;
    inset: 0;
    z-index: 5;
    pointer-events: none;
    filter: drop-shadow(0 12px 18px rgb(0 0 0 / 0.5));
    opacity: 0.92;
  }
  .tile-wrap.dragging .hit {
    pointer-events: auto;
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
      0 0 0 3px #0d0f12,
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
  .drop.swap {
    border-style: solid;
  }
  .drop.bad {
    border-color: #ff6b6b;
    background: rgb(255 107 107 / 0.12);
  }
</style>
