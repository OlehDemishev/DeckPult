<script lang="ts">
  // A modal dialog (native <dialog>: focus stays inside, Escape closes).
  import type { Snippet } from "svelte";

  let {
    title,
    onclose,
    children,
    actions,
    wide = false,
  }: { title: string; onclose: () => void; children: Snippet; actions?: Snippet; wide?: boolean } = $props();

  let el: HTMLDialogElement | undefined = $state();
  const id = `dlg-${Math.random().toString(36).slice(2)}`;

  $effect(() => {
    el?.showModal();
    return () => el?.close();
  });
</script>

<dialog
  bind:this={el}
  class:wide
  aria-labelledby={id}
  oncancel={(e) => {
    e.preventDefault();
    onclose();
  }}
  onclick={(e) => {
    if (e.target === el) onclose();
  }}
>
  <div class="body">
    <h2 {id}>{title}</h2>
    {@render children()}
  </div>
  {#if actions}
    <div class="actions">{@render actions()}</div>
  {/if}
</dialog>

<style>
  dialog {
    width: min(440px, calc(100vw - 40px));
    max-height: calc(100vh - 60px);
    padding: 0;
    border: 1px solid var(--border);
    border-radius: 12px;
    background: var(--raised);
    color: var(--text);
    box-shadow: var(--shadow-pop);
    display: flex;
    flex-direction: column;
    overflow: hidden;
  }
  dialog:not([open]) {
    display: none;
  }
  dialog.wide {
    width: min(720px, calc(100vw - 40px));
    height: min(620px, calc(100vh - 60px));
  }
  dialog[open] {
    animation: in 180ms var(--ease);
  }
  dialog::backdrop {
    background: rgb(0 0 0 / 0.32);
    animation: fade 180ms var(--ease);
  }
  @keyframes in {
    from {
      opacity: 0;
      transform: translateY(6px) scale(0.98);
    }
  }
  @keyframes fade {
    from {
      opacity: 0;
    }
  }
  .body {
    flex: 1;
    min-height: 0;
    display: flex;
    flex-direction: column;
    gap: 12px;
    padding: 18px 20px 6px;
    overflow: auto;
  }
  h2 {
    margin: 0;
    font-size: 15px;
    font-weight: 650;
  }
  .actions {
    display: flex;
    justify-content: flex-end;
    gap: 8px;
    padding: 14px 20px 16px;
  }
</style>
