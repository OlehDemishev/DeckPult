<script lang="ts">
  // The open page (nothing selected): name, mode, grid, start page.
  import { autoGrid, autoMode, GRID_MAX_COLS, GRID_MAX_ROWS, ROTATIONS, type Mode, type Rotation } from "../lib/geometry/screen";
  import type { MessageKey } from "../lib/i18n";
  import { renamePage, setPageGrid, setPageMode, setStartPage } from "../lib/model/commands";
  import { MAX_TEXT_BYTES, pageMode, startPageId } from "../lib/model/doc";
  import type { Editor } from "../lib/store/editor.svelte";
  import AppearanceEditor from "./AppearanceEditor.svelte";
  import SwipeEditor from "./SwipeEditor.svelte";
  import TextField from "./TextField.svelte";

  let { ed }: { ed: Editor } = $props();

  const page = $derived(ed.page!);
  const screen = $derived(ed.screen!);
  const mode = $derived(pageMode(page));
  const auto = $derived(autoGrid(screen));
  const custom = $derived(!!page.cols);
  const isStart = $derived(!!ed.doc && startPageId(ed.doc) === page.pageId);
  const appRule = $derived(page.pageId ? (ed.pageAppRule?.(page.pageId) ?? null) : null);
  const installedApps = $derived(ed.installedApps ?? []);
  const modes: Array<Mode | null> = [null, "grid", "ring", "carousel", "single"];

  /** "Landscape", "Portrait, upside down", ... for how the deck stands; degrees on a round screen. */
  function rotationName(r: Rotation): string {
    if (screen.round) return `${r}°`;
    const landscape = screen.width >= screen.height === ((r - ed.rotation) % 180 === 0);
    return ed.t(`editor.rotation.${landscape ? "landscape" : "portrait"}${r >= 180 ? "_flipped" : ""}` as MessageKey);
  }

  function setGrid(cols: number, rows: number) {
    const i = ed.pageIndex;
    const ok = ed.apply((doc) => {
      const p = doc.pages[i]!;
      const ordered = ed.pageIsOrdered({ ...p, cols, rows });
      return setPageGrid(doc, i, cols, rows, cols ? { cols, rows } : auto, ordered);
    });
    if (!ok && cols) ed.toast(ed.t("editor.page.grid_too_small"), "error");
  }

  function setMode(m: Mode | null) {
    const i = ed.pageIndex;
    ed.apply((doc) => {
      const p = doc.pages[i]!;
      const next = m ?? autoMode(screen);
      return setPageMode(doc, i, m, ed.grid, next !== "grid");
    });
    ed.ringPage = 0;
  }
</script>

<div class="section-head"><h2>{ed.t("editor.inspector.page")}</h2></div>

<TextField
  {ed}
  label={ed.t("editor.page.name")}
  value={page.name ?? ""}
  max={MAX_TEXT_BYTES}
  oninput={(v) => ed.apply((doc) => renamePage(doc, ed.pageIndex, v), { coalesce: `page-name:${ed.pageIndex}` })}
/>

<div class="field">
  <label class="label" for="page-mode">{ed.t("editor.page.mode")}</label>
  <select id="page-mode" class="select" value={mode ?? ""} onchange={(e) => setMode(((e.currentTarget as HTMLSelectElement).value || null) as Mode | null)}>
    {#each modes as m (m ?? "auto")}
      <option value={m ?? ""}>{m ? ed.t(`editor.mode.${m}` as MessageKey) : ed.t("editor.mode.auto", { mode: ed.t(`editor.mode.${autoMode(screen)}` as MessageKey) })}</option>
    {/each}
  </select>
  <p class="hint">{ed.t(`editor.mode.${mode ?? autoMode(screen)}_hint` as MessageKey)}</p>
</div>

{#if ed.mode === "grid"}
  <div class="field">
    <span class="label" id="grid-label">{ed.t("editor.page.grid")}</span>
    <div class="segmented" role="radiogroup" aria-labelledby="grid-label">
      <button role="radio" aria-checked={!custom} onclick={() => custom && setGrid(0, 0)}>{ed.t("editor.page.grid_auto", { cols: auto.cols, rows: auto.rows })}</button>
      <button role="radio" aria-checked={custom} onclick={() => !custom && setGrid(auto.cols, auto.rows)}>{ed.t("editor.page.grid_custom")}</button>
    </div>
    {#if custom}
      <div class="grid-size">
        <label>
          <span>{ed.t("editor.page.cols")}</span>
          <select class="select" value={page.cols} onchange={(e) => setGrid(Number((e.currentTarget as HTMLSelectElement).value), page.rows ?? 1)}>
            {#each Array.from({ length: GRID_MAX_COLS }, (_, i) => i + 1) as n (n)}<option value={n}>{n}</option>{/each}
          </select>
        </label>
        <span class="x">×</span>
        <label>
          <span>{ed.t("editor.page.rows")}</span>
          <select class="select" value={page.rows} onchange={(e) => setGrid(page.cols ?? 1, Number((e.currentTarget as HTMLSelectElement).value))}>
            {#each Array.from({ length: GRID_MAX_ROWS }, (_, i) => i + 1) as n (n)}<option value={n}>{n}</option>{/each}
          </select>
        </label>
      </div>
    {/if}
  </div>
{/if}

<label class="check">
  <input type="checkbox" checked={isStart} disabled={isStart} onchange={() => ed.apply((doc) => setStartPage(doc, page.pageId ?? ""))} />
  <span>{ed.t("editor.page.start")}</span>
</label>

<div class="field">
  <label class="label" for="page-app-rule">{ed.t("editor.page.auto_app")}</label>
  {#if installedApps.length > 0}
    <select
      id="page-app-rule"
      class="select"
      value={appRule?.app ?? ""}
      onchange={(e) => {
        const val = (e.currentTarget as HTMLSelectElement).value;
        const found = installedApps.find((a) => (a.bundleId || a.name) === val);
        ed.setPageAppRule?.(page.pageId ?? "", val, found?.name ?? "");
      }}
    >
      <option value="">{ed.t("editor.page.auto_app_none")}</option>
      {#if appRule?.app && !installedApps.some((a) => (a.bundleId || a.name) === appRule.app)}
        <option value={appRule.app}>{appRule.appName || appRule.app}</option>
      {/if}
      {#each installedApps as app (app.bundleId || app.path || app.name)}
        <option value={app.bundleId || app.name}>{app.name}</option>
      {/each}
    </select>
  {:else}
    <input
      id="page-app-rule"
      class="input"
      type="text"
      value={appRule?.app ?? ""}
      placeholder={ed.t("editor.host.app_placeholder")}
      oninput={(e) => ed.setPageAppRule?.(page.pageId ?? "", (e.currentTarget as HTMLInputElement).value)}
    />
  {/if}
  <p class="hint">{ed.t("editor.page.auto_app_hint")}</p>
</div>

<label class="check">
  <input
    type="checkbox"
    checked={ed.hostActions?.autoSwitchEnabled ?? true}
    onchange={(e) => ed.setAutoSwitchEnabled?.((e.currentTarget as HTMLInputElement).checked)}
  />
  <span>{ed.t("editor.page.auto_switch_enabled")}</span>
</label>

<p class="hint">{ed.t("editor.page.select_tile_hint")}</p>

<div class="section-head">
  <h2>{ed.t("editor.rotation.deck")}</h2>
  <span class="meta">{rotationName(ed.rotation)}</span>
</div>

<div class="field">
  <span class="label" id="deck-rotation-label">{ed.t("editor.rotation.title")}</span>
  <div class="segmented rotation-picker" role="radiogroup" aria-labelledby="deck-rotation-label">
    {#each ROTATIONS as r (r)}
      <button
        role="radio"
        aria-checked={ed.rotation === r}
        aria-label="{r}° — {rotationName(r)}"
        title={rotationName(r)}
        onclick={() => ed.turn(r)}
      >
        {r}°
      </button>
    {/each}
  </div>
  <p class="hint">{ed.t("editor.rotation.hint")}</p>
</div>

<AppearanceEditor {ed} />

<hr />

<SwipeEditor {ed} />

<style>
  .grid-size {
    display: flex;
    align-items: end;
    gap: 8px;
    margin-top: 8px;
  }
  .grid-size label {
    display: flex;
    flex-direction: column;
    gap: 3px;
    font-size: 11.5px;
    color: var(--muted);
    flex: 1;
  }
  .x {
    padding-bottom: 6px;
    color: var(--muted);
  }
  .check {
    display: flex;
    align-items: center;
    gap: 8px;
  }
  .rotation-picker button {
    font-family: var(--mono);
    font-variant-numeric: tabular-nums;
  }
</style>
