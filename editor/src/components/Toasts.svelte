<script lang="ts">
  import type { Editor } from "../lib/store/editor.svelte";

  let { ed }: { ed: Editor } = $props();
</script>

<div class="toasts" role="status" aria-live="polite">
  {#each ed.toasts as t (t.id)}
    <div class="toast" class:error={t.kind === "error"} role={t.kind === "error" ? "alert" : undefined}>
      <span>{t.text}</span>
      {#if t.action}
        {@const a = t.action}
        <button
          class="btn small ghost"
          onclick={() => {
            const action = a;
            ed.dismiss(t.id);
            action.run();
          }}>{a.label}</button
        >
      {/if}
      <button class="x" aria-label={ed.t("common.close")} onclick={() => ed.dismiss(t.id)}>×</button>
    </div>
  {/each}
</div>

<style>
  .toasts {
    position: fixed;
    left: 50%;
    bottom: 18px;
    transform: translateX(-50%);
    z-index: 100;
    display: flex;
    flex-direction: column;
    gap: 6px;
    align-items: center;
    pointer-events: none;
  }
  .toast {
    pointer-events: auto;
    display: flex;
    align-items: center;
    gap: 8px;
    max-width: min(520px, calc(100vw - 40px));
    padding: 7px 8px 7px 14px;
    border-radius: 10px;
    background: var(--toast);
    color: var(--toast-text);
    box-shadow: var(--shadow-pop);
    font-size: 12.5px;
    animation: up 220ms var(--ease);
  }
  .toast.error {
    background: var(--danger);
    color: #fff;
  }
  .toast :global(.btn) {
    color: inherit;
    font-weight: 650;
  }
  .x {
    border: 0;
    background: transparent;
    color: inherit;
    opacity: 0.7;
    font-size: 16px;
    padding: 0 4px;
  }
  @keyframes up {
    from {
      opacity: 0;
      transform: translateY(8px);
    }
  }
</style>
