<script lang="ts">
  // Browse and apply starter packs grouped into Content Creators and Other Professions.
  import type { MessageKey } from "../lib/i18n";
  import { PRESETS, type PresetCategory, type PresetPack, presetsByCategory, presetTileCount } from "../lib/presets/presets";
  import type { Editor } from "../lib/store/editor.svelte";
  import Dialog from "./Dialog.svelte";

  let { ed, onclose }: { ed: Editor; onclose: () => void } = $props();

  let category = $state<PresetCategory>("creator");
  let selectedId = $state<string>(PRESETS[0]?.id ?? "");
  let fileInput = $state<HTMLInputElement | undefined>();
  let importMode = $state<"append" | "replace">("append");

  let applying = false;

  const list = $derived(presetsByCategory(category));
  const selected = $derived<PresetPack | undefined>(list.find((p) => p.id === selectedId) ?? list[0]);

  function pickCategory(next: PresetCategory) {
    category = next;
    const first = presetsByCategory(next)[0];
    if (first) selectedId = first.id;
  }

  async function apply(mode: "append" | "replace") {
    if (!selected || applying) return;
    applying = true;
    if (await ed.applyPreset(selected, mode)) onclose();
    applying = false;
  }

  function triggerImport(mode: "append" | "replace") {
    importMode = mode;
    if (fileInput) {
      fileInput.value = "";
      fileInput.click();
    }
  }

  async function onFilePicked(e: Event) {
    const file = (e.currentTarget as HTMLInputElement).files?.[0];
    if (!file) return;
    const text = await file.text();
    if (ed.importLayoutJson(text, ed.doc ? importMode : "replace")) onclose();
  }
</script>

<Dialog title={ed.t("editor.presets.title")} {onclose} wide>
  <p class="intro">{ed.t("editor.presets.intro")}</p>

  <div class="segmented" role="tablist" aria-label={ed.t("editor.presets.categories")}>
    <button role="tab" aria-selected={category === "creator"} onclick={() => pickCategory("creator")}>
      {ed.t("editor.presets.cat.creator")}
    </button>
    <button role="tab" aria-selected={category === "professions"} onclick={() => pickCategory("professions")}>
      {ed.t("editor.presets.cat.professions")}
    </button>
    <button role="tab" aria-selected={category === "home"} onclick={() => pickCategory("home")}>
      {ed.t("editor.presets.cat.home")}
    </button>
  </div>

  <div class="grid" role="listbox" aria-label={ed.t("editor.presets.title")}>
    {#each list as p (p.id)}
      {@const active = selected?.id === p.id}
      <button
        class="card"
        class:active
        role="option"
        aria-selected={active}
        onclick={() => (selectedId = p.id)}
        ondblclick={() => apply(ed.doc ? "append" : "replace")}
      >
        <div class="card-head">
          <span class="card-title">{ed.t(`preset.${p.id}.title` as MessageKey)}</span>
          <span class="counts">
            {ed.t("editor.presets.counts", { pages: p.layout.pages.length, tiles: presetTileCount(p) })}
          </span>
        </div>
        <p class="desc">{ed.t(`preset.${p.id}.desc` as MessageKey)}</p>
        <div class="apps">
          {#each p.apps as app (app)}
            <span class="tag">{app}</span>
          {/each}
        </div>
      </button>
    {/each}
  </div>

  <div class="io-bar">
    <input
      bind:this={fileInput}
      type="file"
      accept=".json,application/json"
      style="display: none"
      onchange={onFilePicked}
    />
    <button class="btn small" disabled={!ed.doc} onclick={() => ed.exportCurrentLayout()}>
      {ed.t("editor.presets.export_file")}
    </button>
    <button class="btn small" onclick={() => triggerImport(ed.doc ? "append" : "replace")}>
      {ed.t("editor.presets.import_file")}
    </button>
  </div>

  {#snippet actions()}
    <button class="btn" onclick={onclose}>{ed.t("common.cancel")}</button>
    {#if ed.doc}
      <button class="btn" disabled={!selected} onclick={() => apply("replace")}>
        {ed.t("editor.presets.replace")}
      </button>
      <button class="btn primary" disabled={!selected} onclick={() => apply("append")}>
        {ed.t("editor.presets.add_pages")}
      </button>
    {:else}
      <button class="btn primary" disabled={!selected} onclick={() => apply("replace")}>
        {ed.t("editor.presets.apply")}
      </button>
    {/if}
  {/snippet}
</Dialog>

<style>
  .intro {
    margin: 0;
    color: var(--muted);
    font-size: 12.5px;
  }
  .grid {
    display: grid;
    grid-template-columns: repeat(2, minmax(0, 1fr));
    gap: 10px;
    padding: 2px 0;
  }
  .card {
    display: flex;
    flex-direction: column;
    gap: 8px;
    padding: 12px 13px;
    border-radius: 10px;
    border: 1px solid var(--border);
    background: var(--panel);
    text-align: left;
    cursor: pointer;
    transition:
      border-color 120ms var(--ease),
      background-color 120ms var(--ease);
  }
  .card:hover {
    border-color: var(--border-strong);
    background: var(--hover);
  }
  .card.active {
    border-color: var(--accent);
    background: var(--accent-soft);
  }
  .card-head {
    display: flex;
    align-items: baseline;
    justify-content: space-between;
    gap: 8px;
  }
  .card-title {
    font-weight: 650;
    font-size: 13px;
    color: var(--text);
  }
  .counts {
    font-family: var(--mono);
    font-size: 11px;
    color: var(--muted);
    white-space: nowrap;
  }
  .desc {
    margin: 0;
    font-size: 12px;
    color: var(--muted);
    line-height: 1.4;
  }
  .apps {
    display: flex;
    flex-wrap: wrap;
    gap: 5px;
    margin-top: auto;
  }
  .tag {
    font-size: 11px;
    padding: 2px 7px;
    border-radius: 999px;
    background: var(--field);
    border: 1px solid var(--border);
    color: var(--text);
  }
  @media (max-width: 640px) {
    .grid {
      grid-template-columns: 1fr;
    }
  }
  .io-bar {
    display: flex;
    gap: 8px;
    padding-top: 6px;
    border-top: 1px solid var(--border);
  }
</style>
