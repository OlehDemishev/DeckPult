<script lang="ts">
  // Configures live widgets (TILE_KIND_WIDGET), virtual encoders (TILE_KIND_ENCODER), and host two-state toggles.
  import type { EncoderMode, HostAction, HostStep, WidgetSource } from "../lib/bridge/types";
  import { defaultParams } from "../lib/host/plugins";
  import type { MessageKey } from "../lib/i18n";
  import type { Tile } from "../lib/model/types";
  import type { Editor } from "../lib/store/editor.svelte";
  import AppApproval from "./AppApproval.svelte";
  import PluginBinding from "./PluginBinding.svelte";

  let {
    ed,
    tile,
    mode,
    toggleSide = "off",
  }: { ed: Editor; tile: Tile; mode: "widget" | "encoder" | "hostToggle"; toggleSide?: "off" | "on" } = $props();

  const pageId = $derived(ed.page?.pageId ?? "");
  const keyId = $derived(tile.keyId ?? "");
  const pages = $derived(ed.doc?.pages ?? []);
  const raw = $derived(ed.hostBinding(pageId, keyId));

  const widget = $derived(
    raw && raw.kind === "widget"
      ? raw
      : ({ kind: "widget", source: "clock" as WidgetSource, intervalSec: 5 } satisfies Extract<HostAction, { kind: "widget" }>),
  );
  const encoder = $derived(
    raw && raw.kind === "encoder"
      ? raw
      : ({ kind: "encoder", mode: "volume" as EncoderMode } satisfies Extract<HostAction, { kind: "encoder" }>),
  );
  const toggle = $derived(
    raw && raw.kind === "toggle"
      ? raw
      : ({ kind: "toggle", onSteps: [], offSteps: [] } satisfies Extract<HostAction, { kind: "toggle" }>),
  );

  const widgetSources: WidgetSource[] = ["clock", "cpu", "memory", "volume", "shell"];
  const encoderModes: Array<EncoderMode | "plugin"> = ["volume", "shell", "plugin"];
  type PluginAction = Extract<HostAction, { kind: "plugin" }>;
  const dialPlugin = $derived(raw && raw.kind === "plugin" ? raw : null);

  function setEncoderMode(next: EncoderMode | "plugin") {
    if (next !== "plugin") return save({ ...encoder, mode: next });
    const plugin = (ed.plugins ?? []).find((p) => p.actions.some((a) => a.supportsEncoder));
    const action = plugin?.actions.find((a) => a.supportsEncoder);
    save({ kind: "plugin", pluginId: plugin?.id ?? "", actionId: action?.id ?? "", params: defaultParams(action, true) });
  }

  function save(next: HostAction) {
    if (!pageId || !keyId) return;
    ed.setHostBinding(pageId, keyId, next);
  }

  function currentToggle(): Extract<HostAction, { kind: "toggle" }> {
    const latest = ed.hostBinding(pageId, keyId);
    return latest && latest.kind === "toggle" ? latest : toggle;
  }

  // `toggleSide === "off"` shows what runs when pressing the OFF tile (turning ON -> onSteps);
  // `toggleSide === "on"` shows what runs when pressing the ON tile (turning OFF -> offSteps).
  const activeSteps = $derived(toggleSide === "on" ? toggle.offSteps : toggle.onSteps);

  function setToggleSteps(steps: HostStep[]) {
    const cur = currentToggle();
    save(toggleSide === "on" ? { ...cur, offSteps: steps } : { ...cur, onSteps: steps });
  }

  function addToggleStep(type: HostStep["type"]) {
    if (activeSteps.length >= 20) return;
    const step: HostStep =
      type === "openApp"
        ? { type: "openApp", app: "" }
        : type === "openUrl"
          ? { type: "openUrl", url: "https://" }
          : type === "shell"
            ? { type: "shell", command: "" }
            : type === "switchPage"
              ? { type: "switchPage", pageId: pages[0]?.pageId ?? "" }
              : { type: "delay", ms: 250 };
    setToggleSteps([...activeSteps, step]);
  }
</script>

{#if mode === "widget"}
  <div class="box">
    <p class="hint">{ed.t("editor.widget.hint")}</p>
    <div class="field">
      <label class="label" for="widget-source">{ed.t("editor.widget.source")}</label>
      <select
        id="widget-source"
        class="select"
        value={widget.source}
        onchange={(e) => save({ ...widget, source: (e.currentTarget as HTMLSelectElement).value as WidgetSource })}
      >
        {#each widgetSources as s (s)}
          <option value={s}>{ed.t(`editor.widget.source.${s}` as MessageKey)}</option>
        {/each}
      </select>
    </div>

    <div class="field">
      <label class="label" for="widget-interval">{ed.t("editor.widget.interval")}</label>
      <div class="row">
        <input
          id="widget-interval"
          class="input num"
          type="number"
          min="1"
          max="3600"
          value={widget.intervalSec}
          oninput={(e) =>
            save({
              ...widget,
              intervalSec: Math.max(1, Math.min(3600, Math.round(Number((e.currentTarget as HTMLInputElement).value) || 5))),
            })}
        />
        <span class="hint">{ed.t("editor.widget.seconds")}</span>
      </div>
    </div>

    {#if widget.source === "shell"}
      <div class="field">
        <label class="label" for="widget-cmd">{ed.t("editor.host.command_label")}</label>
        <input
          id="widget-cmd"
          class="input mono"
          type="text"
          value={widget.command ?? ""}
          placeholder={ed.t("editor.host.command_placeholder")}
          oninput={(e) => save({ ...widget, command: (e.currentTarget as HTMLInputElement).value })}
        />
      </div>
      {@const approved = ed.isCommandApproved(widget.command ?? "", widget.workingDir ?? "")}
      <div class="allow-box" class:approved>
        <div class="allow-row">
          <span class="badge" class:ok={approved}>
            {ed.t(approved ? "editor.host.status_approved" : "editor.host.status_unapproved")}
          </span>
          {#if approved}
            <button class="btn small ghost" onclick={() => void ed.revokeCommand(widget.command ?? "", widget.workingDir ?? "")}>
              {ed.t("editor.host.revoke")}
            </button>
          {:else}
            <button
              class="btn small"
              disabled={!(widget.command ?? "").trim()}
              onclick={() => void ed.approveCommand(widget.command ?? "", widget.workingDir ?? "")}
            >
              {ed.t("editor.host.approve")}
            </button>
          {/if}
        </div>
      </div>
    {/if}

    <button class="btn small" onclick={() => void ed.testHostAction(pageId, keyId)}>
      {ed.t("editor.host.test_button")}
    </button>
  </div>

{:else if mode === "encoder"}
  <div class="box">
    <p class="hint">{ed.t("editor.encoder.hint")}</p>
    <div class="field">
      <label class="label" for="enc-mode">{ed.t("editor.encoder.mode")}</label>
      <select
        id="enc-mode"
        class="select"
        value={dialPlugin ? "plugin" : encoder.mode}
        onchange={(e) => setEncoderMode(e.currentTarget.value as EncoderMode | "plugin")}
      >
        {#each encoderModes as m (m)}
          <option value={m}>{ed.t(`editor.encoder.mode.${m}` as MessageKey)}</option>
        {/each}
      </select>
    </div>

    {#if dialPlugin}
      <PluginBinding {ed} binding={dialPlugin} current={() => (ed.hostBinding(pageId, keyId) ?? dialPlugin) as PluginAction} onchange={save} dial />
    {:else if encoder.mode === "shell"}
      {#each [["cwCommand", "editor.encoder.cw"], ["ccwCommand", "editor.encoder.ccw"], ["pressCommand", "editor.encoder.press"]] as const as [field, lbl]}
        {@const cmd = encoder[field] ?? ""}
        {@const approved = ed.isCommandApproved(cmd, encoder.workingDir ?? "")}
        <div class="field">
          <label class="label" for="enc-{field}">{ed.t(lbl as MessageKey)}</label>
          <input
            id="enc-{field}"
            class="input mono"
            type="text"
            value={cmd}
            placeholder={ed.t("editor.host.command_placeholder")}
            oninput={(e) => save({ ...encoder, [field]: (e.currentTarget as HTMLInputElement).value })}
          />
          {#if cmd.trim()}
            <div class="allow-row compact">
              <span class="badge" class:ok={approved}>
                {ed.t(approved ? "editor.host.status_approved" : "editor.host.status_unapproved")}
              </span>
              {#if !approved}
                <button class="btn tiny" onclick={() => void ed.approveCommand(cmd, encoder.workingDir ?? "")}>
                  {ed.t("editor.host.approve")}
                </button>
              {/if}
            </div>
          {/if}
        </div>
      {/each}
    {/if}
  </div>

{:else}
  <div class="box">
    <p class="hint">{ed.t(toggleSide === "on" ? "editor.toggle.host_off_hint" : "editor.toggle.host_on_hint")}</p>
    {#each activeSteps as step, i (i)}
      <div class="step-card">
        <div class="allow-row">
          <span class="step-title">{i + 1}. {ed.t(`editor.host.step.${step.type}` as MessageKey)}</span>
          <button
            class="btn tiny ghost"
            onclick={() => setToggleSteps(activeSteps.filter((_, j) => j !== i))}
            aria-label={ed.t("editor.steps.remove")}
          >×</button>
        </div>
        {#if step.type === "openApp"}
          <input
            class="input"
            type="text"
            value={step.app}
            placeholder={ed.t("editor.host.app_placeholder")}
            oninput={(e) => setToggleSteps(activeSteps.map((s, j) => (j === i ? { type: "openApp", app: (e.currentTarget as HTMLInputElement).value } : s)))}
          />
          <AppApproval {ed} app={step.app} />
        {:else if step.type === "openUrl"}
          <input
            class="input"
            type="url"
            value={step.url}
            placeholder="https://claude.ai"
            oninput={(e) => setToggleSteps(activeSteps.map((s, j) => (j === i ? { type: "openUrl", url: (e.currentTarget as HTMLInputElement).value } : s)))}
          />
        {:else if step.type === "shell"}
          {@const approved = ed.isCommandApproved(step.command, step.workingDir ?? "")}
          <input
            class="input mono"
            type="text"
            value={step.command}
            placeholder={ed.t("editor.host.command_placeholder")}
            oninput={(e) => setToggleSteps(activeSteps.map((s, j) => (j === i ? { ...step, command: (e.currentTarget as HTMLInputElement).value } : s)))}
          />
          <div class="allow-row compact">
            <span class="badge" class:ok={approved}>{ed.t(approved ? "editor.host.status_approved" : "editor.host.status_unapproved")}</span>
            {#if !approved}
              <button class="btn tiny" disabled={!step.command.trim()} onclick={() => void ed.approveCommand(step.command, step.workingDir ?? "")}>
                {ed.t("editor.host.approve")}
              </button>
            {/if}
          </div>
        {:else if step.type === "switchPage"}
          <select
            class="select"
            value={step.pageId}
            onchange={(e) => setToggleSteps(activeSteps.map((s, j) => (j === i ? { type: "switchPage", pageId: (e.currentTarget as HTMLSelectElement).value } : s)))}
          >
            {#each pages as p (p.pageId)}
              <option value={p.pageId}>{p.name || p.pageId}</option>
            {/each}
          </select>
        {:else if step.type === "delay"}
          <input
            class="input num"
            type="number"
            min="10"
            max="30000"
            value={step.ms}
            oninput={(e) => setToggleSteps(activeSteps.map((s, j) => (j === i ? { type: "delay", ms: Math.max(10, Number((e.currentTarget as HTMLInputElement).value) || 100) } : s)))}
          />
        {/if}
      </div>
    {/each}

    <div class="add-row">
      <button class="btn small" onclick={() => addToggleStep("openApp")}>+ {ed.t("editor.host.step.openApp")}</button>
      <button class="btn small" onclick={() => addToggleStep("openUrl")}>+ {ed.t("editor.host.step.openUrl")}</button>
      <button class="btn small" onclick={() => addToggleStep("shell")}>+ {ed.t("editor.host.step.shell")}</button>
      <button class="btn small" onclick={() => addToggleStep("switchPage")}>+ {ed.t("editor.host.step.switchPage")}</button>
    </div>
  </div>
{/if}

<style>
  .box {
    display: flex;
    flex-direction: column;
    gap: 10px;
  }
  .row {
    display: flex;
    align-items: center;
    gap: 8px;
  }
  .num {
    width: 90px;
  }
  .mono {
    font-family: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace;
    font-size: 12px;
  }
  .allow-box {
    padding: 8px 10px;
    border-radius: 8px;
    border: 1px solid rgba(245, 158, 11, 0.35);
    background: rgba(245, 158, 11, 0.08);
  }
  .allow-box.approved {
    border-color: rgba(16, 185, 129, 0.35);
    background: rgba(16, 185, 129, 0.08);
  }
  .allow-row {
    flex-wrap: wrap;
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 8px;
  }
  .allow-row.compact {
    margin-top: 4px;
  }
  .badge {
    font-size: 11px;
    font-weight: 600;
    color: #f59e0b;
  }
  .badge.ok {
    color: #10b981;
  }
  .step-card {
    padding: 8px;
    border-radius: 8px;
    border: 1px solid var(--border);
    background: var(--field-soft);
    display: flex;
    flex-direction: column;
    gap: 6px;
  }
  .step-title {
    font-size: 12px;
    font-weight: 600;
  }
  .btn.tiny {
    padding: 2px 6px;
    font-size: 11px;
    min-height: 22px;
  }
  .add-row {
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
  }
</style>
