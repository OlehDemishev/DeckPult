<script lang="ts">
  // What a tile sends: one action, or a sequence of hotkeys, texts and media keys with pauses between them.
  import { createMacroSession, MAX_MACRO_STEPS, recordMacroKey, type MacroSession } from "../lib/hid/macro";
  import { usAsciiProblems } from "../lib/hid/text";
  import type { MessageKey } from "../lib/i18n";
  import { MAX_DELAY_MS, MAX_TEXT_BYTES, type Step, actionType, mediaNumber, mediaValue } from "../lib/model/doc";
  import { type HidAction, MEDIA_KEYS } from "../lib/model/types";
  import type { Editor } from "../lib/store/editor.svelte";
  import HotkeyField from "./HotkeyField.svelte";
  import TextField from "./TextField.svelte";

  let { ed, steps, onchange, coalesce }: { ed: Editor; steps: Step[]; onchange: (s: Step[], coalesce?: string) => void; coalesce: string } = $props();

  const MAX_STEPS = MAX_MACRO_STEPS;
  const types = ["hotkey", "text", "media"] as const;

  let macroSession = $state<MacroSession | null>(null);
  let recordDelays = $state(true);
  let macroBox = $state<HTMLDivElement | undefined>();

  function startMacro() {
    macroSession = createMacroSession(recordDelays);
    queueMicrotask(() => macroBox?.focus());
  }

  function stopMacro(commit: boolean) {
    const s = macroSession;
    macroSession = null;
    if (commit && s && s.steps.length > 0) onchange(s.steps);
  }

  function onMacroKeyDown(e: KeyboardEvent) {
    if (!macroSession) return;
    e.preventDefault();
    e.stopPropagation();
    macroSession = recordMacroKey(macroSession, e, performance.now());
  }

  function setStep(i: number, step: Step, typing = false) {
    onchange(steps.map((s, j) => (j === i ? step : s)), typing ? `${coalesce}:${i}` : undefined);
  }

  function blank(type: (typeof types)[number]): HidAction {
    return type === "hotkey" ? { hotkey: {} } : type === "text" ? { text: "" } : { media: mediaValue(1) };
  }

  function move(i: number, d: number) {
    const j = i + d;
    if (j < 0 || j >= steps.length) return;
    const next = steps.slice();
    [next[i], next[j]] = [next[j]!, next[i]!];
    onchange(next);
  }
</script>

<ol class="steps">
  {#each steps as step, i (i)}
    {@const type = actionType(step.action) ?? (typeof step.action.text === "string" ? "text" : "hotkey")}
    <li class="step">
      <div class="head">
        {#if steps.length > 1}<span class="n">{i + 1}</span>{/if}
        <div class="segmented small" role="radiogroup" aria-label={ed.t("editor.action.type")}>
          {#each types as t (t)}
            <button role="radio" aria-checked={type === t} onclick={() => type !== t && setStep(i, { ...step, action: blank(t) })}>{ed.t(`editor.action.${t}` as MessageKey)}</button>
          {/each}
        </div>
        {#if steps.length > 1}
          <span class="tools">
            <button class="btn ghost icon small" aria-label={ed.t("editor.steps.up")} disabled={i === 0} onclick={() => move(i, -1)}>↑</button>
            <button class="btn ghost icon small" aria-label={ed.t("editor.steps.down")} disabled={i === steps.length - 1} onclick={() => move(i, 1)}>↓</button>
            <button class="btn ghost icon small" aria-label={ed.t("editor.steps.remove")} onclick={() => onchange(steps.filter((_, j) => j !== i))}>×</button>
          </span>
        {/if}
      </div>

      {#if type === "hotkey"}
        <HotkeyField {ed} value={step.action.hotkey ?? {}} onchange={(h) => setStep(i, { ...step, action: { ...step.action, hotkey: h } })} />
      {:else if type === "text"}
        {@const text = typeof step.action.text === "string" ? step.action.text : ""}
        {@const bad = usAsciiProblems(text)}
        <TextField
          {ed}
          label={ed.t("editor.action.text_label")}
          hideLabel
          multiline
          value={text}
          max={MAX_TEXT_BYTES}
          placeholder={ed.t("editor.action.text_placeholder")}
          oninput={(v) => setStep(i, { ...step, action: { ...step.action, text: v } }, true)}
        />
        {#if bad.length}
          <p class="hint warn" role="status">{ed.t("editor.warning.text_not_us_chars", { chars: bad.join(" ") })}</p>
        {:else}
          <p class="hint">{ed.t("editor.action.text_hint")}</p>
        {/if}
      {:else}
        <select
          class="select"
          aria-label={ed.t("editor.action.media")}
          value={mediaNumber(step.action)}
          onchange={(e) => setStep(i, { ...step, action: { media: mediaValue(Number((e.currentTarget as HTMLSelectElement).value)) } })}
        >
          {#each MEDIA_KEYS.slice(1) as _, k (k)}
            <option value={k + 1}>{ed.t(`editor.media.${k + 1}` as MessageKey)}</option>
          {/each}
        </select>
      {/if}

      {#if i < steps.length - 1}
        <label class="delay">
          <span>{ed.t("editor.steps.wait")}</span>
          <input
            class="input num"
            type="number"
            min="0"
            max={MAX_DELAY_MS}
            step="50"
            value={step.delayMs}
            onchange={(e) => {
              const v = Math.max(0, Math.min(MAX_DELAY_MS, Math.round(Number((e.currentTarget as HTMLInputElement).value) || 0)));
              (e.currentTarget as HTMLInputElement).value = String(v);
              setStep(i, { ...step, delayMs: v });
            }}
          />
          <span>{ed.t("editor.steps.ms")}</span>
        </label>
      {/if}
    </li>
  {/each}
</ol>
<div class="bottom-bar">
  <button class="btn small add" disabled={steps.length >= MAX_STEPS || !!macroSession} onclick={() => onchange([...steps, { action: { hotkey: {} }, delayMs: 0 }])}>
    + {ed.t("editor.steps.add")}
  </button>
  {#if macroSession}
    <button class="btn small primary" onclick={() => stopMacro(true)}>
      ■ {ed.t("editor.macro.stop", { n: macroSession.steps.length })}
    </button>
    <button class="btn small ghost" onclick={() => stopMacro(false)}>
      {ed.t("common.cancel")}
    </button>
  {:else}
    <button class="btn small" onclick={startMacro}>
      ● {ed.t("editor.macro.record")}
    </button>
  {/if}
</div>

{#if macroSession}
  <div
    class="macro-capture"
    bind:this={macroBox}
    tabindex="0"
    role="textbox"
    aria-readonly="true"
    aria-label={ed.t("editor.macro.capture_label")}
    onkeydown={onMacroKeyDown}
  >
    <span class="macro-dot" aria-hidden="true"></span>
    <span>{ed.t("editor.macro.listening", { n: macroSession.steps.length, max: MAX_STEPS })}</span>
  </div>
  <label class="check macro-delay">
    <input
      type="checkbox"
      checked={recordDelays}
      onchange={(e) => {
        recordDelays = (e.currentTarget as HTMLInputElement).checked;
        if (macroSession) macroSession = { ...macroSession, recordDelays };
      }}
    />
    <span>{ed.t("editor.macro.record_delays")}</span>
  </label>
{/if}

<style>
  .steps {
    list-style: none;
    margin: 0;
    padding: 0;
    display: flex;
    flex-direction: column;
    gap: 8px;
  }
  .step {
    display: flex;
    flex-direction: column;
    gap: 6px;
    padding: 8px;
    border: 1px solid var(--border);
    border-radius: 8px;
    background: var(--field-soft);
  }
  .head {
    display: flex;
    align-items: center;
    gap: 6px;
  }
  .head .segmented {
    flex: 1;
    min-width: 0;
  }
  .n {
    font-size: 11px;
    font-weight: 650;
    color: var(--muted);
    width: 14px;
    text-align: center;
  }
  .tools {
    margin-left: auto;
    display: flex;
  }
  .delay {
    display: flex;
    align-items: center;
    gap: 6px;
    font-size: 12px;
    color: var(--muted);
  }
  .num {
    width: 80px;
  }
  .add {
    align-self: flex-start;
  }
  .bottom-bar {
    display: flex;
    flex-wrap: wrap;
    gap: 6px;
    align-items: center;
  }
  .macro-capture {
    display: flex;
    align-items: center;
    gap: 8px;
    padding: 8px 10px;
    border-radius: 8px;
    border: 1.5px solid #ef4444;
    background: rgba(239, 68, 68, 0.1);
    font-size: 12px;
    outline: none;
  }
  .macro-dot {
    width: 8px;
    height: 8px;
    border-radius: 999px;
    background: #ef4444;
    flex: none;
  }
  .macro-delay {
    font-size: 12px;
  }
</style>
