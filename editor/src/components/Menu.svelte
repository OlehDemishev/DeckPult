<script lang="ts" module>
  export interface MenuItem {
    label: string;
    run: () => void;
    danger?: boolean;
    disabled?: boolean;
    separator?: boolean;
  }
</script>

<script lang="ts">
  // A small pop-up menu: opens from its button, arrow keys move, Enter runs, Escape or a click outside closes.
  import { tick } from "svelte";

  let { items, label, align = "right" }: { items: MenuItem[]; label: string; align?: "left" | "right" } = $props();
  let open = $state(false);
  let button: HTMLButtonElement | undefined = $state();
  let list: HTMLDivElement | undefined = $state();

  async function toggle() {
    open = !open;
    if (open) {
      await tick();
      list?.querySelector<HTMLButtonElement>("button:not(:disabled)")?.focus();
    }
  }

  function close(refocus = true) {
    open = false;
    if (refocus) button?.focus();
  }

  function onKey(e: KeyboardEvent) {
    const buttons = [...(list?.querySelectorAll<HTMLButtonElement>("button:not(:disabled)") ?? [])];
    const i = buttons.indexOf(document.activeElement as HTMLButtonElement);
    if (e.key === "Escape") {
      e.preventDefault();
      e.stopPropagation();
      close();
    } else if (e.key === "ArrowDown") {
      e.preventDefault();
      buttons[(i + 1) % buttons.length]?.focus();
    } else if (e.key === "ArrowUp") {
      e.preventDefault();
      buttons[(i - 1 + buttons.length) % buttons.length]?.focus();
    } else if (e.key === "Tab") close(false);
  }

  function outside(e: PointerEvent) {
    if (open && !list?.contains(e.target as Node) && !button?.contains(e.target as Node)) close(false);
  }
</script>

<svelte:window onpointerdown={outside} />

<span class="wrap">
  <button
    bind:this={button}
    class="btn ghost icon small trigger"
    aria-haspopup="menu"
    aria-expanded={open}
    aria-label={label}
    title={label}
    onclick={(e) => {
      e.stopPropagation();
      void toggle();
    }}
  >
    <svg viewBox="0 0 16 16" width="14" height="14" aria-hidden="true"
      ><circle cx="3.5" cy="8" r="1.4" fill="currentColor" /><circle cx="8" cy="8" r="1.4" fill="currentColor" /><circle
        cx="12.5"
        cy="8"
        r="1.4"
        fill="currentColor"
      /></svg
    >
  </button>
  {#if open}
    <div class="menu" class:left={align === "left"} role="menu" tabindex="-1" bind:this={list} onkeydown={onKey}>
      {#each items as item, i (i)}
        {#if item.separator}
          <div class="sep" role="separator"></div>
        {/if}
        <button
          role="menuitem"
          class:danger={item.danger}
          disabled={item.disabled}
          onclick={(e) => {
            e.stopPropagation();
            close();
            item.run();
          }}>{item.label}</button
        >
      {/each}
    </div>
  {/if}
</span>

<style>
  .wrap {
    position: relative;
    display: inline-flex;
  }
  .menu {
    position: absolute;
    top: calc(100% + 4px);
    right: 0;
    z-index: 50;
    min-width: 190px;
    padding: 4px;
    border: 1px solid var(--border);
    border-radius: 8px;
    background: var(--raised);
    box-shadow: var(--shadow-pop);
    transform-origin: top right;
    animation: pop 140ms var(--ease);
  }
  .menu.left {
    right: auto;
    left: 0;
    transform-origin: top left;
  }
  @keyframes pop {
    from {
      opacity: 0;
      transform: scale(0.96);
    }
  }
  button[role="menuitem"] {
    display: block;
    width: 100%;
    padding: 5px 10px;
    border: 0;
    border-radius: 5px;
    background: transparent;
    text-align: left;
  }
  button[role="menuitem"]:hover:not(:disabled),
  button[role="menuitem"]:focus-visible {
    background: var(--accent);
    color: var(--accent-text);
    outline: none;
  }
  button[role="menuitem"].danger {
    color: var(--danger);
  }
  button[role="menuitem"].danger:hover,
  button[role="menuitem"].danger:focus-visible {
    background: var(--danger);
    color: #fff;
  }
  button:disabled {
    opacity: 0.4;
  }
  .sep {
    height: 1px;
    margin: 4px 6px;
    background: var(--border);
  }
</style>
