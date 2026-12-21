<script lang="ts">
  // Only in a plain browser: plays the app's part (connect a deck, change it elsewhere, make a send fail).
  import type { Editor } from "../lib/store/editor.svelte";

  let { ed }: { ed: Editor } = $props();
  let open = $state(false);
  const d = $derived(ed.device);
</script>

{#if ed.mock && d}
  {@const mock = ed.mock}
  <div class="mock" class:open>
    <button class="btn small ghost" aria-expanded={open} onclick={() => (open = !open)}>{ed.t("editor.mock.title")}</button>
    {#if open}
      <div class="body">
        <p class="hint">{ed.t("editor.mock.hint")}</p>
        <button class="btn small" onclick={() => mock.setConnected(d.deviceId, !d.connected)}>{d.connected ? ed.t("editor.mock.disconnect") : ed.t("editor.mock.connect")}</button>
        <button class="btn small" onclick={() => mock.changeOnDeck(d.deviceId)}>{ed.t("editor.mock.change_on_deck")}</button>
        <button class="btn small" onclick={() => mock.failNextSend(d.deviceId, "link")}>{ed.t("editor.mock.fail_send")}</button>
        <button class="btn small" onclick={() => mock.failNextSend(d.deviceId, "storage_full")}>{ed.t("editor.mock.fail_storage")}</button>
      </div>
    {/if}
  </div>
{/if}

<style>
  .mock {
    position: fixed;
    left: 10px;
    bottom: 10px;
    z-index: 60;
    padding: 4px;
    border-radius: 10px;
    border: 1px dashed var(--border-strong);
    background: var(--panel);
    font-size: 12px;
  }
  .body {
    display: flex;
    flex-direction: column;
    gap: 4px;
    padding: 4px;
    width: 200px;
  }
  .body p {
    margin: 0 0 4px;
  }
</style>
