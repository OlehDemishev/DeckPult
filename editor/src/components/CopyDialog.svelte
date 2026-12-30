<script lang="ts">
  // Copy another deck's pages and what their keys do onto this one, re-flowed for this screen.
  import type { DeckCopy, Editor } from "../lib/store/editor.svelte";
  import Dialog from "./Dialog.svelte";

  let { ed, onclose }: { ed: Editor; onclose: () => void } = $props();

  const others = $derived(ed.devices.filter((d) => d.deviceId !== ed.deviceId));
  let source = $state("");
  let result = $state<DeckCopy | null>(null);
  let loading = $state(false);

  $effect(() => {
    if (!source && others[0]) source = others[0].deviceId;
  });

  $effect(() => {
    const id = source;
    if (!id) return;
    loading = true;
    result = null;
    void ed.copyPreview(id).then((r) => {
      if (source === id) {
        result = r;
        loading = false;
      }
    });
  });

  const tiles = $derived(result ? result.doc.pages.reduce((n, p) => n + (p.tiles ?? []).length, 0) : 0);
  const keys = $derived(result ? Object.keys(result.actions.bindings).length : 0);
</script>

<Dialog title={ed.t("editor.copy.title", { name: ed.device?.name ?? "" })} {onclose}>
  <div class="field">
    <label class="label" for="copy-source">{ed.t("editor.copy.from")}</label>
    <select id="copy-source" class="select" bind:value={source}>
      {#each others as d (d.deviceId)}
        <option value={d.deviceId}>{d.name}</option>
      {/each}
    </select>
  </div>
  {#if loading}
    <p class="hint">{ed.t("editor.copy.loading")}</p>
  {:else if result}
    <p>{ed.t("editor.copy.summary", { pages: result.doc.pages.length, tiles })}</p>
    {#if keys || result.actions.appRules.length}
      <p>{ed.t("editor.copy.actions", { keys, rules: result.actions.appRules.length })}</p>
    {/if}
    {#if result.extraPages}<p class="hint warn">{ed.t("editor.copy.extra_pages", { n: result.extraPages })}</p>{/if}
    {#if result.droppedPages}<p class="hint error">{ed.t("editor.copy.dropped_pages", { n: result.droppedPages })}</p>{/if}
    <p class="hint">{ed.t(ed.doc ? "editor.copy.replaces" : "editor.copy.creates")}</p>
  {/if}
  {#snippet actions()}
    <button class="btn" onclick={onclose}>{ed.t("common.cancel")}</button>
    <button
      class="btn primary"
      disabled={!result}
      onclick={() => {
        if (result) void ed.copyDeck(result);
        onclose();
      }}>{ed.t("editor.copy.apply")}</button
    >
  {/snippet}
</Dialog>

<style>
  p {
    margin: 0;
  }
</style>
