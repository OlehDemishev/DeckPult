<script lang="ts">
  // Per-page directional swipes (left, right, up, down): defaults to page switching, editable to any navigation or HID action.
  import type { MessageKey } from "../lib/i18n";
  import {
    SWIPE_DIRS,
    applySwipesToAllPages,
    setPageSwipe,
    swipeActionName,
    swipeActionValue,
    swipeBindingOf,
    swipeDirValue,
    swipeStepsOf,
    withSwipeSteps,
  } from "../lib/model/commands";
  import type { Step } from "../lib/model/doc";
  import type { SwipeActionName, SwipeBinding, SwipeDirName } from "../lib/model/types";
  import type { Editor } from "../lib/store/editor.svelte";
  import StepsEditor from "./StepsEditor.svelte";

  let { ed }: { ed: Editor } = $props();

  let activeDir = $state<SwipeDirName>("left");

  const page = $derived(ed.page!);
  const pages = $derived(ed.doc?.pages ?? []);
  const otherPages = $derived(pages.filter((_, i) => i !== ed.pageIndex));
  const binding = $derived(swipeBindingOf(page, activeDir));
  const action = $derived<SwipeActionName>(swipeActionName(binding));

  const ACTIONS: readonly SwipeActionName[] = ["default", "next_page", "prev_page", "back", "open_page", "hid", "none"];
  const ARROWS: Record<SwipeDirName, string> = { left: "←", right: "→", up: "↑", down: "↓" };

  function defaultSummary(dir: SwipeDirName): string {
    if (dir === "left") return ed.t("editor.swipe.action.next_page");
    if (dir === "right") return ed.t("editor.swipe.action.prev_page");
    return ed.t("editor.swipe.action.none");
  }

  function summaryFor(dir: SwipeDirName): string {
    const b = swipeBindingOf(page, dir);
    const act = swipeActionName(b);
    if (act === "default") return defaultSummary(dir);
    if (act === "open_page") {
      const target = pages.find((p) => p.pageId === b?.targetPageId);
      return target?.name || b?.targetPageId || ed.t("editor.swipe.action.open_page");
    }
    return ed.t(`editor.swipe.action.${act}` as MessageKey);
  }

  function setAction(nextAction: SwipeActionName) {
    if (nextAction === "default") {
      ed.apply((doc) => setPageSwipe(doc, ed.pageIndex, activeDir, null));
      return;
    }
    let next: SwipeBinding = {
      direction: swipeDirValue(activeDir),
      action: swipeActionValue(nextAction),
    };
    if (nextAction === "open_page") {
      const fallback = binding?.targetPageId && otherPages.some((p) => p.pageId === binding.targetPageId)
        ? binding.targetPageId
        : (otherPages[0]?.pageId ?? "");
      next.targetPageId = fallback;
    } else if (nextAction === "hid") {
      const existing = swipeStepsOf(binding);
      next = withSwipeSteps(next, existing.length ? existing : [{ action: { hotkey: {} }, delayMs: 0 }]);
    }
    ed.apply((doc) => setPageSwipe(doc, ed.pageIndex, activeDir, next));
  }

  function setTargetPage(targetPageId: string) {
    const next: SwipeBinding = {
      direction: swipeDirValue(activeDir),
      action: swipeActionValue("open_page"),
      targetPageId,
    };
    ed.apply((doc) => setPageSwipe(doc, ed.pageIndex, activeDir, next));
  }

  function setSteps(steps: Step[], coalesce?: string) {
    const base: SwipeBinding = {
      direction: swipeDirValue(activeDir),
      action: swipeActionValue("hid"),
    };
    const next = withSwipeSteps(base, steps);
    ed.apply((doc) => setPageSwipe(doc, ed.pageIndex, activeDir, next), coalesce ? { coalesce } : {});
  }

  function applyAll() {
    ed.apply((doc) => applySwipesToAllPages(doc, ed.pageIndex));
    ed.toast(ed.t("editor.swipe.applied_all"));
  }
</script>

<div class="section-head">
  <h2>{ed.t("editor.swipe.title")}</h2>
  {#if pages.length > 1}
    <button class="btn small ghost" onclick={applyAll}>{ed.t("editor.swipe.apply_all")}</button>
  {/if}
</div>

<div class="dir-grid" role="tablist" aria-label={ed.t("editor.swipe.title")}>
  {#each SWIPE_DIRS as dir (dir)}
    {@const custom = swipeActionName(swipeBindingOf(page, dir)) !== "default"}
    <button
      role="tab"
      class="dir-card"
      class:active={activeDir === dir}
      class:custom
      aria-selected={activeDir === dir}
      onclick={() => (activeDir = dir)}
    >
      <span class="dir-head">
        <span class="arrow" aria-hidden="true">{ARROWS[dir]}</span>
        <span class="dir-name">{ed.t(`editor.swipe.dir.${dir}` as MessageKey)}</span>
      </span>
      <span class="dir-val">{summaryFor(dir)}</span>
    </button>
  {/each}
</div>

<div class="field">
  <label class="label" for="swipe-action">{ed.t(`editor.swipe.dir.${activeDir}` as MessageKey)}</label>
  <select
    id="swipe-action"
    class="select"
    value={action}
    onchange={(e) => setAction((e.currentTarget as HTMLSelectElement).value as SwipeActionName)}
  >
    {#each ACTIONS as act (act)}
      <option value={act} disabled={act === "open_page" && otherPages.length === 0}>
        {act === "default"
          ? ed.t("editor.swipe.action.default", { action: defaultSummary(activeDir) })
          : ed.t(`editor.swipe.action.${act}` as MessageKey)}
      </option>
    {/each}
  </select>
</div>

{#if action === "open_page"}
  <div class="field">
    <label class="label" for="swipe-target">{ed.t("editor.action.target")}</label>
    <select
      id="swipe-target"
      class="select"
      value={binding?.targetPageId ?? ""}
      onchange={(e) => setTargetPage((e.currentTarget as HTMLSelectElement).value)}
    >
      {#each otherPages as p (p.pageId)}
        <option value={p.pageId}>{p.name || p.pageId}</option>
      {/each}
    </select>
  </div>
{:else if action === "hid"}
  <StepsEditor {ed} steps={swipeStepsOf(binding)} onchange={setSteps} coalesce="swipe:{ed.pageIndex}:{activeDir}" />
{/if}

<p class="hint">{ed.t("editor.swipe.hint")}</p>

<style>
  .dir-grid {
    display: grid;
    grid-template-columns: repeat(2, minmax(0, 1fr));
    gap: 6px;
  }
  .dir-card {
    display: flex;
    flex-direction: column;
    gap: 2px;
    padding: 7px 9px;
    border-radius: 8px;
    border: 1px solid var(--border);
    background: var(--field);
    text-align: left;
    cursor: pointer;
    transition:
      border-color 120ms var(--ease),
      background-color 120ms var(--ease);
  }
  .dir-card:hover {
    border-color: var(--border-strong);
    background: var(--hover);
  }
  .dir-card.active {
    border-color: var(--accent);
    background: var(--accent-soft);
  }
  .dir-head {
    display: flex;
    align-items: center;
    gap: 5px;
    font-size: 11.5px;
    font-weight: 600;
    color: var(--text);
  }
  .arrow {
    font-family: var(--mono);
    color: var(--accent);
  }
  .dir-val {
    font-size: 11px;
    color: var(--muted);
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .dir-card.custom .dir-val {
    color: var(--text);
  }
</style>
