<script lang="ts">
  // The deck holds a layout changed elsewhere while this computer has its own edits: the user picks one.
  import type { Editor } from "../lib/store/editor.svelte";
  import Dialog from "./Dialog.svelte";

  let { ed, onclose }: { ed: Editor; onclose: () => void } = $props();
</script>

<Dialog title={ed.t("editor.conflict.title")} {onclose}>
  <p>{ed.t("editor.conflict.text", { name: ed.device?.name ?? "" })}</p>
  <div class="choices">
    <button
      class="choice"
      onclick={() => {
        onclose();
        void ed.resolve("computer");
      }}
    >
      <strong>{ed.t("editor.conflict.keep_computer")}</strong>
      <span>{ed.t("editor.conflict.keep_computer_text")}</span>
    </button>
    <button
      class="choice"
      onclick={() => {
        onclose();
        void ed.resolve("deck");
      }}
    >
      <strong>{ed.t("editor.conflict.keep_deck")}</strong>
      <span>{ed.t("editor.conflict.keep_deck_text")}</span>
    </button>
  </div>
  {#if !ed.device?.connected}<p class="hint">{ed.t("editor.conflict.offline")}</p>{/if}
  {#snippet actions()}
    <button class="btn" onclick={onclose}>{ed.t("editor.conflict.later")}</button>
  {/snippet}
</Dialog>

<style>
  p {
    margin: 0;
  }
  .choices {
    display: flex;
    flex-direction: column;
    gap: 8px;
  }
  .choice {
    display: flex;
    flex-direction: column;
    gap: 2px;
    text-align: left;
    padding: 10px 12px;
    border: 1px solid var(--border-strong);
    border-radius: 9px;
    background: var(--field);
    transition:
      border-color 120ms var(--ease),
      background-color 120ms var(--ease);
  }
  .choice:hover,
  .choice:focus-visible {
    border-color: var(--accent);
    background: var(--accent-soft);
    outline: none;
  }
  .choice span {
    font-size: 12px;
    color: var(--muted);
  }
</style>
