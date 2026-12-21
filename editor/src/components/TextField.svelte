<script lang="ts">
  // A text field limited in UTF-8 bytes (the deck stores bytes, not characters). Valid text is passed on while the
  // user types; text over the limit stays in the field with a message and is not passed on.
  import { untrack } from "svelte";
  import { utf8Bytes } from "../lib/model/doc";
  import type { Editor } from "../lib/store/editor.svelte";

  let {
    ed,
    label,
    value,
    max,
    oninput,
    oncommit,
    placeholder = "",
    disabled = false,
    autofocus = false,
    hint = "",
    hideLabel = false,
    multiline = false,
  }: {
    ed: Editor;
    label: string;
    value: string;
    max: number;
    oninput?: (v: string) => void;
    oncommit?: (v: string) => void;
    placeholder?: string;
    disabled?: boolean;
    autofocus?: boolean;
    hint?: string;
    hideLabel?: boolean;
    multiline?: boolean;
  } = $props();

  const id = `f-${Math.random().toString(36).slice(2)}`;
  let text = $state(untrack(() => value)); // filled from the start, so that `autofocus` can select it
  let focused = $state(false);
  let el: HTMLInputElement | HTMLTextAreaElement | undefined = $state();

  // Follow the document (undo, another tile) unless the user is typing an over-long text right now. Only `value` may
  // run this: if typing ran it too, it would put the old value back before `oninput` passes the new text on.
  $effect(() => {
    const v = value;
    untrack(() => {
      if (!focused || utf8Bytes(text) <= max) text = v;
    });
  });
  $effect(() => {
    if (autofocus) {
      el?.focus();
      el?.select();
    }
  });

  const bytes = $derived(utf8Bytes(text));
  const over = $derived(bytes > max);
  const near = $derived(bytes >= max - 8);
</script>

<div class="field">
  <label class="label" class:visually-hidden={hideLabel} for={id}>{label}</label>
  {#if multiline}
  <textarea
    {id}
    bind:this={el}
    class="input"
    class:invalid={over}
    rows="2"
    spellcheck="false"
    autocomplete="off"
    {placeholder}
    {disabled}
    bind:value={text}
    aria-invalid={over}
    aria-describedby="{id}-msg"
    oninput={() => {
      if (!over) oninput?.(text);
    }}
    onfocus={() => (focused = true)}
    onblur={() => {
      focused = false;
      if (over) text = value;
      else oncommit?.(text);
    }}
    onkeydown={(e) => {
      if (e.key === "Escape") {
        text = value;
        (e.currentTarget as HTMLTextAreaElement).blur();
      }
    }}
  ></textarea>
  {:else}
  <input
    {id}
    bind:this={el}
    class="input"
    class:invalid={over}
    type="text"
    spellcheck="false"
    autocomplete="off"
    {placeholder}
    {disabled}
    bind:value={text}
    aria-invalid={over}
    aria-describedby="{id}-msg"
    oninput={() => {
      if (!over) oninput?.(text);
    }}
    onfocus={() => (focused = true)}
    onblur={() => {
      focused = false;
      if (over) text = value;
      else oncommit?.(text);
    }}
    onkeydown={(e) => {
      if (e.key === "Enter" && !over) {
        oncommit?.(text);
        (e.currentTarget as HTMLInputElement).blur();
      }
      if (e.key === "Escape") {
        text = value;
        (e.currentTarget as HTMLInputElement).blur();
      }
    }}
  />
  {/if}
  <div id="{id}-msg" class="hint" class:error={over} aria-live="polite">
    {#if over}
      {ed.t("editor.field.too_long", { bytes, max })}
    {:else if near}
      {ed.t("editor.field.bytes_left", { left: max - bytes })}
    {:else if hint}
      {hint}
    {/if}
  </div>
</div>

<style>
  textarea {
    resize: vertical;
    min-height: 44px;
    font: inherit;
  }
  .hint:empty {
    display: none;
  }
</style>
