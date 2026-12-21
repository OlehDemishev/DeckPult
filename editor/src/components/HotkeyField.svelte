<script lang="ts">
  // A hotkey: recorded by pressing it, or put together by hand for keys the system keeps for itself (Cmd+Space,
  // Cmd+Tab, the Windows key, Print Screen ...). Keys are stored as HID usages of their position (KeyboardEvent.code).
  import { KEYS, type KeyInfo, MAC_MODIFIER_GLYPH, type ModifierName, type Recording, keyByUsage, modifierNames, modifierOrder, recordKey } from "../lib/hid/keys";
  import type { MessageKey } from "../lib/i18n";
  import { MAX_KEYCODES } from "../lib/model/doc";
  import { MODIFIER, type Hotkey } from "../lib/model/types";
  import type { Editor } from "../lib/store/editor.svelte";

  let { ed, value, onchange }: { ed: Editor; value: Hotkey; onchange: (h: Hotkey) => void } = $props();

  let recording = $state(false);
  let rec = $state<Recording>({ modifiers: 0, keycodes: [], unknown: false });
  let held = new Set<string>();
  let box: HTMLDivElement | undefined = $state();

  const modifiers = $derived(value.modifiers ?? 0);
  const keycodes = $derived(value.keycodes ?? []);
  const mac = $derived(ed.platform === "macos");

  export function keyLabel(k: KeyInfo | undefined, usage: number): string {
    if (!k) return `#${usage.toString(16)}`;
    if (mac && k.macGlyph) return k.macGlyph;
    if (k.name) return ed.t(`editor.key.${k.name}` as MessageKey);
    const local = ed.layoutMap?.get(k.code);
    if (local && (k.group === "letter" || k.group === "symbol" || k.group === "digit")) return local.toUpperCase();
    return k.glyph ?? k.code;
  }

  function modLabel(m: ModifierName): string {
    return mac ? MAC_MODIFIER_GLYPH[m] : ed.t(`editor.mod.${m}` as MessageKey);
  }

  function start() {
    recording = true;
    rec = { modifiers: 0, keycodes: [], unknown: false };
    held = new Set();
    box?.focus();
  }

  function stop(commit: boolean) {
    recording = false;
    if (commit && (rec.keycodes.length || rec.modifiers)) onchange(clean({ modifiers: rec.modifiers, keycodes: rec.keycodes }));
  }

  function clean(h: Hotkey): Hotkey {
    const out: Hotkey = {};
    if (h.modifiers) out.modifiers = h.modifiers;
    if (h.keycodes?.length) out.keycodes = h.keycodes;
    return out;
  }

  function onKeyDown(e: KeyboardEvent) {
    if (!recording) return;
    if (e.key === "Tab" && !e.ctrlKey && !e.altKey && !e.metaKey) {
      stop(true);
      return;
    }
    e.preventDefault();
    e.stopPropagation();
    held.add(e.code);
    rec = recordKey(rec, e, MAX_KEYCODES);
  }

  function onKeyUp(e: KeyboardEvent) {
    if (!recording) return;
    e.preventDefault();
    held.delete(e.code);
    // Done once every key is up again (and something other than modifiers was pressed).
    if (held.size === 0 && rec.keycodes.length) stop(true);
  }

  function toggleMod(m: ModifierName) {
    onchange(clean({ modifiers: modifiers ^ MODIFIER[m], keycodes }));
  }

  function addKey(usage: number) {
    if (!usage || keycodes.includes(usage) || keycodes.length >= MAX_KEYCODES) return;
    onchange(clean({ modifiers, keycodes: [...keycodes, usage] }));
  }

  function removeKey(usage: number) {
    onchange(clean({ modifiers, keycodes: keycodes.filter((k) => k !== usage) }));
  }

  const groups: Array<KeyInfo["group"]> = ["letter", "digit", "symbol", "edit", "nav", "function", "numpad", "system", "intl"];
  const shown = $derived(recording ? rec : { modifiers, keycodes, unknown: false });
</script>

<div class="hotkey">
  <div
    class="display"
    class:recording
    bind:this={box}
    tabindex={recording ? 0 : -1}
    role="textbox"
    aria-readonly="true"
    aria-label={ed.t("editor.hotkey.label")}
    onkeydown={onKeyDown}
    onkeyup={onKeyUp}
    onblur={() => recording && stop(true)}
  >
    {#each modifierNames(shown.modifiers, ed.platform) as m (m)}
      <kbd>{modLabel(m)}</kbd>
    {/each}
    {#each shown.keycodes as k (k)}
      <kbd>{keyLabel(keyByUsage(k), k)}</kbd>
    {/each}
    {#if !shown.modifiers && !shown.keycodes.length}
      <span class="placeholder">{recording ? ed.t("editor.hotkey.press") : ed.t("editor.hotkey.none")}</span>
    {/if}
  </div>
  {#if recording}
    <button class="btn small" onclick={() => stop(false)}>{ed.t("common.cancel")}</button>
  {:else}
    <button class="btn small" onclick={start}>{ed.t("editor.hotkey.record")}</button>
  {/if}
</div>
{#if recording}
  <p class="hint" aria-live="polite">{rec.unknown ? ed.t("editor.hotkey.unknown_key") : ed.t("editor.hotkey.recording_hint")}</p>
{/if}

<details class="manual">
  <summary>{ed.t("editor.hotkey.manual")}</summary>
  <div class="mods" role="group" aria-label={ed.t("editor.hotkey.modifiers")}>
    {#each modifierOrder(ed.platform) as m (m)}
      <button class="btn small mod" aria-pressed={!!(modifiers & MODIFIER[m])} onclick={() => toggleMod(m)}>
        {mac ? `${MAC_MODIFIER_GLYPH[m]} ${ed.t(`editor.mod.${m}_mac` as MessageKey)}` : ed.t(`editor.mod.${m}` as MessageKey)}
      </button>
    {/each}
  </div>
  <div class="keys">
    {#each keycodes as k (k)}
      <span class="chip"
        ><kbd>{keyLabel(keyByUsage(k), k)}</kbd>
        <button class="x" aria-label={ed.t("editor.hotkey.remove_key", { key: keyLabel(keyByUsage(k), k) })} onclick={() => removeKey(k)}>×</button></span
      >
    {/each}
    <select
      class="select"
      aria-label={ed.t("editor.hotkey.add_key")}
      disabled={keycodes.length >= MAX_KEYCODES}
      onchange={(e) => {
        addKey(Number((e.currentTarget as HTMLSelectElement).value));
        (e.currentTarget as HTMLSelectElement).value = "";
      }}
    >
      <option value="">{ed.t("editor.hotkey.add_key")}</option>
      {#each groups as g (g)}
        <optgroup label={ed.t(`editor.keygroup.${g}` as MessageKey)}>
          {#each KEYS.filter((k) => k.group === g) as k (k.usage)}
            <option value={k.usage} disabled={keycodes.includes(k.usage)}>{keyLabel(k, k.usage)}</option>
          {/each}
        </optgroup>
      {/each}
    </select>
  </div>
  <p class="hint">{ed.t(mac ? "editor.hotkey.swallowed_mac" : "editor.hotkey.swallowed_win")}</p>
</details>

<style>
  .hotkey {
    display: flex;
    gap: 6px;
    align-items: center;
  }
  .display {
    flex: 1;
    min-height: 30px;
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 4px;
    padding: 3px 6px;
    border: 1px solid var(--border-strong);
    border-radius: 6px;
    background: var(--field);
  }
  .display.recording {
    border-color: var(--accent);
    box-shadow: 0 0 0 3px var(--accent-soft);
    outline: none;
  }
  .placeholder {
    color: var(--faint);
    font-size: 12px;
  }
  .manual summary {
    font-size: 12px;
    color: var(--muted);
    cursor: default;
    margin-top: 6px;
  }
  .mods {
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
    margin: 8px 0 6px;
  }
  .mod[aria-pressed="true"] {
    background: var(--accent);
    color: var(--accent-text);
    border-color: transparent;
  }
  .keys {
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
    align-items: center;
  }
  .keys .select {
    width: auto;
    flex: 1;
    min-width: 120px;
  }
  .chip {
    display: inline-flex;
    align-items: center;
  }
  .x {
    border: 0;
    background: transparent;
    color: var(--muted);
    padding: 0 3px;
  }
</style>
