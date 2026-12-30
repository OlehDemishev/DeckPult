<script lang="ts">
  // The actions to build a page from: drag one onto the deck, or click it to put it in the first free place.
  import { symbolGlyph } from "../lib/icons/symbols";
  import { type PaletteItem, paletteGroups, searchPalette } from "../lib/model/palette";
  import type { Editor } from "../lib/store/editor.svelte";

  let { ed }: { ed: Editor } = $props();

  let query = $state("");
  let opened = $state<Record<string, boolean>>({});

  const groups = $derived(
    paletteGroups({
      t: ed.t,
      pluginText: ed.pluginText,
      plugins: ed.plugins,
      apps: ed.installedApps,
      otherPage: ed.doc?.pages.find((_, i) => i !== ed.pageIndex)?.pageId,
    }),
  );
  const shown = $derived(searchPalette(groups, query));
  const isOpen = (id: string, folded = false) => opened[id] ?? !folded;

  function take(item: PaletteItem) {
    return { tile: item.tile, binding: item.binding ?? null, index: (ed.page?.tiles ?? []).length, colSpan: 1, rowSpan: 1, gripX: 0.5, gripY: 0.5, item };
  }
</script>

<input class="input search" type="search" placeholder={ed.t("editor.palette.search")} aria-label={ed.t("editor.palette.search")} bind:value={query} />
{#if !query}<p class="hint">{ed.t("editor.palette.hint")}</p>{/if}

{#each shown as g (g.id)}
  {@const open = query ? true : isOpen(g.id, g.folded)}
  <section>
    <h3>
      <button class="group" aria-expanded={open} onclick={() => (opened[g.id] = !open)}>
        <svg viewBox="0 0 16 16" width="10" height="10" aria-hidden="true" class:open><path d="m6 3 5 5-5 5" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" /></svg>
        {g.name}
      </button>
    </h3>
    {#if open}
      <ul>
        {#each g.items as item (item.id)}
          <li>
            <button
              class="action"
              data-action={item.id}
              title={item.hint}
              onpointerdown={(e) => ed.carry.arm(e, () => take(item))}
              onclick={() => !ed.carry.justDropped && ed.insertAction(item)}
            >
              <span class="glyph" aria-hidden="true">{symbolGlyph(item.icon)}</span>
              <span class="name">{item.name}</span>
            </button>
          </li>
        {/each}
      </ul>
    {/if}
  </section>
{:else}
  <p class="hint">{ed.t("editor.palette.nothing")}</p>
{/each}

<style>
  .search {
    flex: none;
  }
  h3 {
    margin: 0 0 2px;
  }
  .group {
    display: flex;
    align-items: center;
    gap: 6px;
    width: 100%;
    padding: 4px 2px;
    border: 0;
    background: none;
    color: var(--muted);
    font-size: 12px;
    font-weight: 650;
    text-align: left;
  }
  .group:hover {
    color: var(--text);
  }
  .group svg {
    transition: transform 160ms var(--ease);
  }
  .group svg.open {
    transform: rotate(90deg);
  }
  ul {
    margin: 0;
    padding: 0;
    list-style: none;
    display: flex;
    flex-direction: column;
    gap: 2px;
  }
  .action {
    display: flex;
    align-items: center;
    gap: 10px;
    width: 100%;
    padding: 5px 8px 5px 5px;
    border: 0;
    border-radius: 9px;
    background: transparent;
    color: var(--text);
    font-size: 13px;
    text-align: left;
    cursor: grab;
  }
  .action:hover {
    background: var(--hover);
  }
  .action:active {
    background: var(--active);
  }
  .action:focus-visible {
    outline: 2px solid var(--accent);
    outline-offset: -2px;
  }
  .glyph {
    flex: none;
    display: grid;
    place-items: center;
    width: 28px;
    height: 28px;
    border-radius: 8px;
    background: var(--raised);
    font-family: "Deck Symbols";
    font-size: 16px;
    line-height: 1;
  }
  .name {
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
</style>
