<script lang="ts">
  // Right column: the actions to drag onto the deck, or the settings of the selected tile or the page; problems below.
  // Selecting a tile opens its settings, letting it go brings the actions back.
  import type { MessageKey } from "../lib/i18n";
  import type { Editor } from "../lib/store/editor.svelte";
  import ActionPalette from "./ActionPalette.svelte";
  import PageInspector from "./PageInspector.svelte";
  import TileInspector from "./TileInspector.svelte";

  let { ed }: { ed: Editor } = $props();

  let tab = $state<"actions" | "settings">("actions");
  let shown: string | null = null;
  $effect(() => {
    const key = ed.selectedKey;
    if (key === shown) return;
    shown = key;
    tab = key ? "settings" : "actions";
  });

  const pageIssues = $derived(ed.issues.filter((i) => i.pageIndex === ed.pageIndex || i.pageIndex === undefined));
</script>

<aside class="inspector" aria-label={ed.t("editor.inspector.label")}>
  {#if ed.page && ed.screen}
    <div class="segmented tabs" role="tablist" aria-label={ed.t("editor.inspector.label")}>
      <button role="tab" aria-selected={tab === "actions"} onclick={() => (tab = "actions")}>{ed.t("editor.palette.title")}</button>
      <button role="tab" aria-selected={tab === "settings"} onclick={() => (tab = "settings")}>{ed.t(ed.selectedTile ? "editor.inspector.tile" : "editor.inspector.page")}</button>
    </div>
    {#if tab === "actions"}
      <ActionPalette {ed} />
    {:else if ed.selectedTile}
      {#key ed.selectedTile.keyId}
        <TileInspector {ed} tile={ed.selectedTile} />
      {/key}
    {:else}
      <PageInspector {ed} />
    {/if}
  {/if}

  {#if pageIssues.length}
    <section class="issues" aria-live="polite">
      <h3>{ed.t("editor.problems.title")}</h3>
      <ul>
        {#each pageIssues as issue, i (i)}
          <li class={issue.level}>
            {#if issue.keyId}
              <button class="link" onclick={() => ed.select(issue.keyId ?? null)}>{ed.t(issue.key as MessageKey, issue.params)}</button>
            {:else}
              {ed.t(issue.key as MessageKey, issue.params)}
            {/if}
          </li>
        {/each}
      </ul>
    </section>
  {/if}
</aside>

<style>
  .inspector {
    display: flex;
    flex-direction: column;
    gap: 14px;
    padding: 14px 16px 24px;
    border-left: 1px solid var(--border);
    background: var(--panel);
    overflow: auto;
  }
  .tabs {
    flex: none;
  }
  .inspector :global(.section-head) {
    display: flex;
    align-items: baseline;
    justify-content: space-between;
    gap: 8px;
  }
  .inspector :global(h2) {
    margin: 0;
    font-size: 13px;
    font-weight: 650;
  }
  .inspector :global(.meta) {
    font-size: 11.5px;
    color: var(--faint);
  }
  .inspector :global(hr) {
    width: 100%;
    border: 0;
    border-top: 1px solid var(--border);
    margin: 2px 0;
  }
  .issues h3 {
    margin: 0 0 6px;
    font-size: 12px;
    font-weight: 650;
  }
  .issues ul {
    margin: 0;
    padding: 0;
    list-style: none;
    display: flex;
    flex-direction: column;
    gap: 4px;
  }
  .issues li {
    font-size: 12px;
    padding: 6px 8px 6px 10px;
    border-radius: 6px;
    border-left: 3px solid var(--danger);
    background: var(--danger-soft);
  }
  .issues li.warning {
    border-left-color: var(--warn);
    background: var(--warn-soft);
  }
  .link {
    border: 0;
    padding: 0;
    background: none;
    text-align: left;
    color: inherit;
    text-decoration: underline;
    text-decoration-color: color-mix(in srgb, currentColor, transparent 60%);
  }
</style>
