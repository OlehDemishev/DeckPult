<script lang="ts">
  // Configures what a TILE_KIND_HOST tile runs on this computer (D-030, D-034, D-050, D-060).
  import type { HostAction, HostStep } from "../lib/bridge/types";
  import { defaultParams } from "../lib/host/plugins";
  import type { MessageKey } from "../lib/i18n";
  import type { Tile } from "../lib/model/types";
  import type { Editor } from "../lib/store/editor.svelte";
  import AppApproval from "./AppApproval.svelte";
  import PluginBinding from "./PluginBinding.svelte";

  let { ed, tile }: { ed: Editor; tile: Tile } = $props();

  const pageId = $derived(ed.page?.pageId ?? "");
  const keyId = $derived(tile.keyId ?? "");
  const pages = $derived(ed.doc?.pages ?? []);
  const plugins = $derived(ed.plugins ?? []);
  type HostKind = "openApp" | "openUrl" | "shell" | "multi" | "switchPage" | "plugin";
  type SimpleHostAction = Extract<HostAction, { kind: HostKind }>;

  const rawBinding = $derived(ed.hostBinding(pageId, keyId));
  const binding = $derived<SimpleHostAction>(
    rawBinding &&
      (rawBinding.kind === "openApp" ||
        rawBinding.kind === "openUrl" ||
        rawBinding.kind === "shell" ||
        rawBinding.kind === "multi" ||
        rawBinding.kind === "switchPage" ||
        rawBinding.kind === "plugin")
      ? rawBinding
      : { kind: "openApp", app: "" },
  );

  const hostKinds: HostKind[] = ["openApp", "openUrl", "shell", "multi", "switchPage", "plugin"];

  function currentBinding(): SimpleHostAction {
    const latest = ed.hostBinding(pageId, keyId);
    if (
      latest &&
      (latest.kind === "openApp" ||
        latest.kind === "openUrl" ||
        latest.kind === "shell" ||
        latest.kind === "multi" ||
        latest.kind === "switchPage" ||
        latest.kind === "plugin")
    ) {
      return latest;
    }
    return binding;
  }

  function setBinding(next: HostAction) {
    if (!pageId || !keyId) return;
    ed.setHostBinding(pageId, keyId, next);
  }

  function setSwitchPage(val: string) {
    const cur = currentBinding();
    if (cur.kind === "openApp" || cur.kind === "openUrl" || cur.kind === "shell") {
      setBinding({ ...cur, ...(val ? { switchPageId: val } : { switchPageId: undefined }) });
    }
  }

  function switchKind(kind: HostKind) {
    if (binding.kind === kind) return;
    switch (kind) {
      case "openApp":
        setBinding({ kind: "openApp", app: "" });
        break;
      case "openUrl":
        setBinding({ kind: "openUrl", url: "https://" });
        break;
      case "shell":
        setBinding({ kind: "shell", command: "" });
        break;
      case "multi":
        setBinding({ kind: "multi", steps: [{ type: "openApp", app: "" }] });
        break;
      case "switchPage":
        setBinding({ kind: "switchPage", pageId: pages[0]?.pageId ?? "" });
        break;
      case "plugin": {
        const firstPlugin = plugins[0];
        const firstAction = firstPlugin?.actions[0];
        setBinding({
          kind: "plugin",
          pluginId: firstPlugin?.id ?? "",
          actionId: firstAction?.id ?? "",
          params: defaultParams(firstAction),
        });
        break;
      }
    }
  }

  function addStep(type: HostStep["type"]) {
    if (binding.kind !== "multi" || binding.steps.length >= 20) return;
    let step: HostStep;
    switch (type) {
      case "openApp":
        step = { type: "openApp", app: "" };
        break;
      case "openUrl":
        step = { type: "openUrl", url: "https://" };
        break;
      case "shell":
        step = { type: "shell", command: "" };
        break;
      case "switchPage":
        step = { type: "switchPage", pageId: pages[0]?.pageId ?? "" };
        break;
      case "delay":
        step = { type: "delay", ms: 250 };
        break;
    }
    setBinding({ kind: "multi", steps: [...binding.steps, step] });
  }

  function updateStep(index: number, step: HostStep) {
    if (binding.kind !== "multi") return;
    const steps = binding.steps.slice();
    steps[index] = step;
    setBinding({ kind: "multi", steps });
  }

  function removeStep(index: number) {
    if (binding.kind !== "multi") return;
    setBinding({ kind: "multi", steps: binding.steps.filter((_, i) => i !== index) });
  }

  function moveStep(index: number, delta: number) {
    if (binding.kind !== "multi") return;
    const to = index + delta;
    if (to < 0 || to >= binding.steps.length) return;
    const steps = binding.steps.slice();
    const [item] = steps.splice(index, 1);
    steps.splice(to, 0, item!);
    setBinding({ kind: "multi", steps });
  }
</script>

<div class="host-box">
  <p class="hint">{ed.t("editor.host.local_hint")}</p>

  <div class="field">
    <label class="label" for="host-kind">{ed.t("editor.host.type")}</label>
    <select
      id="host-kind"
      class="select"
      value={binding.kind}
      onchange={(e) => switchKind((e.currentTarget as HTMLSelectElement).value as HostKind)}
    >
      {#each hostKinds as k (k)}
        <option value={k}>{ed.t(`editor.host.kind.${k}` as MessageKey)}</option>
      {/each}
    </select>
  </div>

  {#if binding.kind === "openApp"}
    {#if ed.installedApps.length > 0}
      <div class="field">
        <label class="label" for="host-app-pick">{ed.t("editor.host.pick_app")}</label>
        <select
          id="host-app-pick"
          class="select"
          value={ed.installedApps.find((a) => a.bundleId === binding.app || a.name === binding.app)?.bundleId ?? ""}
          onchange={(e) => {
            const val = (e.currentTarget as HTMLSelectElement).value;
            if (!val) return;
            const found = ed.installedApps.find((a) => a.bundleId === val || a.name === val);
            const cur = currentBinding();
            if (cur.kind === "openApp") setBinding({ ...cur, app: found?.bundleId || found?.name || val });
          }}
        >
          <option value="">{ed.t("editor.host.pick_app_placeholder")}</option>
          {#each ed.installedApps as app (app.bundleId || app.path || app.name)}
            <option value={app.bundleId || app.name}>{app.name}</option>
          {/each}
        </select>
      </div>
    {/if}

    <div class="field">
      <label class="label" for="host-app-input">{ed.t("editor.host.app_label")}</label>
      <input
        id="host-app-input"
        class="input"
        type="text"
        value={binding.app}
        placeholder={ed.t("editor.host.app_placeholder")}
        oninput={(e) => setBinding({ ...binding, app: (e.currentTarget as HTMLInputElement).value })}
      />
    </div>
    <AppApproval {ed} app={binding.app} />

    <div class="field">
      <label class="label" for="host-switch-page">{ed.t("editor.host.also_switch_page")}</label>
      <select
        id="host-switch-page"
        class="select"
        value={binding.switchPageId ?? ""}
        onchange={(e) => setSwitchPage((e.currentTarget as HTMLSelectElement).value)}
      >
        <option value="">{ed.t("editor.host.no_page_switch")}</option>
        {#each pages as p (p.pageId)}
          <option value={p.pageId}>{p.name || p.pageId}</option>
        {/each}
      </select>
      <p class="hint">{ed.t("editor.host.also_switch_hint")}</p>
    </div>

  {:else if binding.kind === "openUrl"}
    <div class="field">
      <label class="label" for="host-url-input">{ed.t("editor.host.url_label")}</label>
      <input
        id="host-url-input"
        class="input"
        type="url"
        value={binding.url}
        placeholder="https://claude.ai"
        oninput={(e) => setBinding({ ...binding, url: (e.currentTarget as HTMLInputElement).value })}
      />
    </div>

    <div class="field">
      <label class="label" for="host-url-page">{ed.t("editor.host.also_switch_page")}</label>
      <select
        id="host-url-page"
        class="select"
        value={binding.switchPageId ?? ""}
        onchange={(e) => setSwitchPage((e.currentTarget as HTMLSelectElement).value)}
      >
        <option value="">{ed.t("editor.host.no_page_switch")}</option>
        {#each pages as p (p.pageId)}
          <option value={p.pageId}>{p.name || p.pageId}</option>
        {/each}
      </select>
    </div>

  {:else if binding.kind === "shell"}
    <div class="field">
      <label class="label" for="host-cmd-input">{ed.t("editor.host.command_label")}</label>
      <textarea
        id="host-cmd-input"
        class="input mono"
        rows="3"
        value={binding.command}
        placeholder={ed.t("editor.host.command_placeholder")}
        oninput={(e) => setBinding({ ...binding, command: (e.currentTarget as HTMLTextAreaElement).value })}
      ></textarea>
    </div>

    <div class="field">
      <label class="label" for="host-wd-input">{ed.t("editor.host.workdir_label")}</label>
      <input
        id="host-wd-input"
        class="input mono"
        type="text"
        value={binding.workingDir ?? ""}
        placeholder="~/Projects"
        oninput={(e) => {
          const val = (e.currentTarget as HTMLInputElement).value;
          setBinding({ ...binding, ...(val ? { workingDir: val } : { workingDir: undefined }) });
        }}
      />
    </div>

    {@const approved = ed.isCommandApproved(binding.command, binding.workingDir ?? "")}
    <div class="allow-box" class:approved>
      <div class="allow-row">
        <span class="badge" class:ok={approved}>
          {ed.t(approved ? "editor.host.status_approved" : "editor.host.status_unapproved")}
        </span>
        {#if approved}
          <button class="btn small ghost" onclick={() => void ed.revokeCommand(binding.command, binding.workingDir ?? "")}>
            {ed.t("editor.host.revoke")}
          </button>
        {:else}
          <button
            class="btn small"
            disabled={!binding.command.trim()}
            onclick={() => void ed.approveCommand(binding.command, binding.workingDir ?? "")}
          >
            {ed.t("editor.host.approve")}
          </button>
        {/if}
      </div>
      <p class="hint">{ed.t("editor.host.allowlist_hint")}</p>
    </div>

    <div class="field">
      <label class="label" for="host-shell-page">{ed.t("editor.host.also_switch_page")}</label>
      <select
        id="host-shell-page"
        class="select"
        value={binding.switchPageId ?? ""}
        onchange={(e) => setSwitchPage((e.currentTarget as HTMLSelectElement).value)}
      >
        <option value="">{ed.t("editor.host.no_page_switch")}</option>
        {#each pages as p (p.pageId)}
          <option value={p.pageId}>{p.name || p.pageId}</option>
        {/each}
      </select>
    </div>

  {:else if binding.kind === "switchPage"}
    <div class="field">
      <label class="label" for="host-only-page">{ed.t("editor.action.target")}</label>
      <select
        id="host-only-page"
        class="select"
        value={binding.pageId}
        onchange={(e) => setBinding({ kind: "switchPage", pageId: (e.currentTarget as HTMLSelectElement).value })}
      >
        {#each pages as p (p.pageId)}
          <option value={p.pageId}>{p.name || p.pageId}</option>
        {/each}
      </select>
    </div>

  {:else if binding.kind === "multi"}
    <div class="steps">
      {#each binding.steps as step, i (i)}
        <div class="step-card">
          <div class="step-head">
            <span class="step-title">{i + 1}. {ed.t(`editor.host.step.${step.type}` as MessageKey)}</span>
            <div class="step-btns">
              <button class="btn tiny ghost" disabled={i === 0} onclick={() => moveStep(i, -1)} aria-label={ed.t("editor.steps.up")}>↑</button>
              <button class="btn tiny ghost" disabled={i === binding.steps.length - 1} onclick={() => moveStep(i, 1)} aria-label={ed.t("editor.steps.down")}>↓</button>
              <button class="btn tiny ghost" onclick={() => removeStep(i)} aria-label={ed.t("editor.steps.remove")}>×</button>
            </div>
          </div>

          {#if step.type === "openApp"}
            <input
              class="input"
              type="text"
              value={step.app}
              placeholder={ed.t("editor.host.app_placeholder")}
              oninput={(e) => updateStep(i, { type: "openApp", app: (e.currentTarget as HTMLInputElement).value })}
            />
            <AppApproval {ed} app={step.app} />
          {:else if step.type === "openUrl"}
            <input
              class="input"
              type="url"
              value={step.url}
              placeholder="https://claude.ai"
              oninput={(e) => updateStep(i, { type: "openUrl", url: (e.currentTarget as HTMLInputElement).value })}
            />
          {:else if step.type === "shell"}
            {@const stepApproved = ed.isCommandApproved(step.command, step.workingDir ?? "")}
            <input
              class="input mono"
              type="text"
              value={step.command}
              placeholder={ed.t("editor.host.command_placeholder")}
              oninput={(e) => updateStep(i, { ...step, command: (e.currentTarget as HTMLInputElement).value })}
            />
            <div class="allow-row compact">
              <span class="badge" class:ok={stepApproved}>
                {ed.t(stepApproved ? "editor.host.status_approved" : "editor.host.status_unapproved")}
              </span>
              {#if !stepApproved}
                <button
                  class="btn tiny"
                  disabled={!step.command.trim()}
                  onclick={() => void ed.approveCommand(step.command, step.workingDir ?? "")}
                >
                  {ed.t("editor.host.approve")}
                </button>
              {/if}
            </div>
          {:else if step.type === "switchPage"}
            <select
              class="select"
              value={step.pageId}
              onchange={(e) => updateStep(i, { type: "switchPage", pageId: (e.currentTarget as HTMLSelectElement).value })}
            >
              {#each pages as p (p.pageId)}
                <option value={p.pageId}>{p.name || p.pageId}</option>
              {/each}
            </select>
          {:else if step.type === "delay"}
            <div class="delay-row">
              <input
                class="input"
                type="number"
                min="10"
                max="30000"
                step="50"
                value={step.ms}
                oninput={(e) => updateStep(i, { type: "delay", ms: Math.max(10, Math.min(30000, Number((e.currentTarget as HTMLInputElement).value) || 100)) })}
              />
              <span class="hint">ms</span>
            </div>
          {/if}
        </div>
      {/each}
    </div>

    <div class="add-row">
      <button class="btn small" onclick={() => addStep("openApp")}>+ {ed.t("editor.host.step.openApp")}</button>
      <button class="btn small" onclick={() => addStep("openUrl")}>+ {ed.t("editor.host.step.openUrl")}</button>
      <button class="btn small" onclick={() => addStep("shell")}>+ {ed.t("editor.host.step.shell")}</button>
      <button class="btn small" onclick={() => addStep("switchPage")}>+ {ed.t("editor.host.step.switchPage")}</button>
      <button class="btn small" onclick={() => addStep("delay")}>+ {ed.t("editor.host.step.delay")}</button>
    </div>

  {:else if binding.kind === "plugin"}
    <PluginBinding {ed} {binding} current={() => currentBinding() as Extract<HostAction, { kind: "plugin" }>} onchange={setBinding} />
  {/if}

  <div class="test-row">
    <button class="btn small" onclick={() => void ed.testHostAction(pageId, keyId)}>
      {ed.t("editor.host.test_button")}
    </button>
  </div>
</div>

<style>
  .host-box {
    display: flex;
    flex-direction: column;
    gap: 10px;
  }
  .mono {
    font-family: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace;
    font-size: 12px;
  }
  textarea.input {
    resize: vertical;
    min-height: 60px;
    padding: 8px 10px;
  }
  .allow-box {
    padding: 8px 10px;
    border-radius: 8px;
    border: 1px solid rgba(245, 158, 11, 0.35);
    background: rgba(245, 158, 11, 0.08);
    display: flex;
    flex-direction: column;
    gap: 6px;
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
  .steps {
    display: flex;
    flex-direction: column;
    gap: 8px;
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
  .step-head {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 6px;
  }
  .step-title {
    font-size: 12px;
    font-weight: 600;
  }
  .step-btns {
    display: flex;
    gap: 2px;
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
  .delay-row {
    display: flex;
    align-items: center;
    gap: 6px;
  }
  .test-row {
    display: flex;
    justify-content: flex-start;
    padding-top: 4px;
  }
</style>
