<script lang="ts">
  // Manage installed DeckPult plugins and edit their local computer-only settings (D-060).
  import type { PluginField, PluginManifest } from "../lib/bridge/types";
  import { antigravityHookSettings, claudeHookSettings, codexHookSettings, hookPortFrom } from "../lib/host/claude-hook";
  import type { Editor } from "../lib/store/editor.svelte";
  import { LAMP_PLUGIN } from "../lib/host/lamps";
  import Dialog from "./Dialog.svelte";

  let { ed, onclose, onhome }: { ed: Editor; onclose: () => void; onhome: () => void } = $props();

  const plugins = $derived(ed.plugins ?? []);
  let selectedId = $state<string>("");
  let draft = $state<Record<string, unknown>>({});
  let loadingSettings = $state(false);
  let saving = $state(false);
  let copiedSnippet = $state("");

  const selected = $derived<PluginManifest | undefined>(
    plugins.find((p) => p.id === selectedId) ?? plugins[0],
  );

  $effect(() => {
    void ed.refreshPlugins();
  });

  $effect(() => {
    const p = selected;
    if (!p) return;
    if (selectedId !== p.id) selectedId = p.id;
    let cancelled = false;
    loadingSettings = true;
    void ed.getPluginSettings(p.id).then((loaded) => {
      if (cancelled) return;
      const merged: Record<string, unknown> = {};
      for (const f of p.settings) {
        if (loaded[f.key] !== undefined) merged[f.key] = loaded[f.key];
        else if (f.defaultValue !== undefined) merged[f.key] = f.defaultValue;
      }
      draft = { ...loaded, ...merged };
      loadingSettings = false;
    });
    return () => {
      cancelled = true;
    };
  });

  // What the plugin reports (a device being added, say) changes while the dialog is open. Only these fields are read
  // again: the others may hold what the user is typing.
  $effect(() => {
    const p = selected;
    const reported = p?.settings.filter((f) => f.readOnly && !f.managed) ?? [];
    if (!p || reported.length === 0) return;
    const timer = setInterval(async () => {
      const loaded = await ed.getPluginSettings(p.id);
      if (selectedId !== p.id) return;
      for (const f of reported) {
        if (f.key in loaded && draft[f.key] !== loaded[f.key]) draft = { ...draft, [f.key]: loaded[f.key] };
      }
    }, 1500);
    return () => clearInterval(timer);
  });

  function setField(field: PluginField, value: unknown) {
    draft = { ...draft, [field.key]: value };
  }

  async function saveSettings() {
    if (!selected) return;
    saving = true;
    try {
      const { settings, id } = selected;
      const without = (drop: (f: PluginField) => boolean | undefined) => {
        const keys = new Set(settings.filter(drop).map((f) => f.key));
        return Object.fromEntries(Object.entries(draft).filter(([key]) => !keys.has(key)));
      };
      const saved = await ed.savePluginSettings(id, without((f) => f.readOnly || f.managed));
      if (saved) draft = without((f) => f.once);
    } finally {
      saving = false;
    }
  }

  /** What connects each agent to the deck: pasted by the user, DeckPult writes into none of these files. */
  const hookSnippets = $derived.by(() => {
    const port = hookPortFrom(draft.hookPort);
    return [
      { agent: "claude", title: "editor.plugins.claude_hook_title" as const, hint: "editor.plugins.claude_hook_hint" as const, text: claudeHookSettings(port, ed.platform) },
      { agent: "codex", title: "editor.plugins.codex_hook_title" as const, hint: "editor.plugins.codex_hook_hint" as const, text: codexHookSettings(port, ed.platform) },
      { agent: "antigravity", title: "editor.plugins.antigravity_hook_title" as const, hint: "editor.plugins.antigravity_hook_hint" as const, text: antigravityHookSettings(port, ed.platform) },
    ];
  });

  async function copySnippet(agent: string, text: string) {
    try {
      await navigator.clipboard?.writeText(text);
      copiedSnippet = agent;
      setTimeout(() => (copiedSnippet = ""), 2000);
    } catch {
      // Clipboard unavailable in test environment
    }
  }
</script>

<Dialog title={ed.t("editor.plugins.title")} {onclose} wide>
  <div class="top-row">
    <p class="intro">{ed.t("editor.plugins.intro")}</p>
    <div class="status-group">
      <span class="pill" class:live={ed.pluginsConnected}>
        <span class="dot" aria-hidden="true"></span>
        {ed.t(ed.pluginsConnected ? "editor.plugins.status_connected" : "editor.plugins.status_offline")}
      </span>
      <button class="btn small ghost" onclick={() => void ed.refreshPlugins()}>
        {ed.t("editor.plugins.refresh")}
      </button>
    </div>
  </div>

  {#if plugins.length === 0}
    <p class="empty">{ed.pluginHint}</p>
  {:else}
    <div class="layout">
      <div class="list" role="listbox" aria-label={ed.t("editor.plugins.title")}>
        {#each plugins as p (p.id)}
          {@const active = selected?.id === p.id}
          <button
            class="plugin-card"
            class:active
            role="option"
            aria-selected={active}
            onclick={() => (selectedId = p.id)}
          >
            <div class="card-head">
              <span class="name">{ed.pluginText(p.name)}</span>
              <span class="ver">v{p.version}</span>
            </div>
            <span class="meta">{ed.t("editor.plugins.actions_count", { n: p.actions.length })}</span>
          </button>
        {/each}
      </div>

      {#if selected}
        <div class="detail">
          <div class="detail-head">
            <h3>{ed.pluginText(selected.name)}</h3>
            <span class="ver">v{selected.version}</span>
          </div>
          <p class="desc">{ed.pluginText(selected.description)}</p>

          <div class="section">
            <span class="sec-title">{ed.t("editor.plugins.actions_heading")}</span>
            <div class="chips">
              {#each selected.actions as act (act.id)}
                <span class="chip" title={ed.pluginText(act.description)}>{ed.pluginText(act.name)}</span>
              {/each}
            </div>
          </div>

          <div class="section">
            <span class="sec-title">{ed.t("editor.plugins.settings_heading")}</span>
            {#if selected.id === LAMP_PLUGIN}
              <button class="btn small home" onclick={onhome}>{ed.t("editor.home.open")}</button>
            {:else if selected.settings.every((f) => f.managed)}
              <p class="hint">{ed.t("editor.plugins.no_settings")}</p>
            {:else}
              <div class="form" aria-busy={loadingSettings}>
                {#each selected.settings.filter((f) => !f.managed) as field (field.key)}
                  {@const val = draft[field.key] ?? field.defaultValue ?? (field.type === "boolean" ? false : "")}
                  <div class="field">
                    {#if field.type === "boolean"}
                      <label class="check-row">
                        <input
                          id="plugin-set-{field.key}"
                          type="checkbox"
                          checked={Boolean(val)}
                          onchange={(e) => setField(field, (e.currentTarget as HTMLInputElement).checked)}
                        />
                        <span>{ed.pluginText(field.label)}</span>
                      </label>
                    {:else}
                      <label class="label" for="plugin-set-{field.key}">{ed.pluginText(field.label)}</label>
                      {#if field.type === "select"}
                        <select
                          id="plugin-set-{field.key}"
                          class="select"
                          value={String(val)}
                          onchange={(e) => setField(field, (e.currentTarget as HTMLSelectElement).value)}
                        >
                          {#each field.options ?? [] as opt (opt.value)}
                            <option value={opt.value}>{ed.pluginText(opt.label)}</option>
                          {/each}
                        </select>
                      {:else if field.type === "number"}
                        <input
                          id="plugin-set-{field.key}"
                          class="input"
                          type="number"
                          value={String(val)}
                          placeholder={ed.pluginText(field.placeholder)}
                          oninput={(e) => setField(field, Number((e.currentTarget as HTMLInputElement).value))}
                        />
                      {:else if field.type === "textarea"}
                        <textarea
                          id="plugin-set-{field.key}"
                          class="input mono"
                          rows="3"
                          value={String(val)}
                          readonly={field.readOnly}
                          placeholder={ed.pluginText(field.placeholder)}
                          oninput={(e) => setField(field, (e.currentTarget as HTMLTextAreaElement).value)}
                        ></textarea>
                      {:else if field.type === "password"}
                        <input
                          id="plugin-set-{field.key}"
                          class="input"
                          type="password"
                          value={String(val)}
                          placeholder={ed.pluginText(field.placeholder)}
                          oninput={(e) => setField(field, (e.currentTarget as HTMLInputElement).value)}
                        />
                      {:else}
                        <input
                          id="plugin-set-{field.key}"
                          class="input"
                          type="text"
                          value={String(val)}
                          readonly={field.readOnly}
                          placeholder={ed.pluginText(field.placeholder)}
                          oninput={(e) => setField(field, (e.currentTarget as HTMLInputElement).value)}
                        />
                      {/if}
                    {/if}
                  </div>
                {/each}
                <div class="save-row">
                  <button class="btn primary small" disabled={saving || loadingSettings} onclick={() => void saveSettings()}>
                    {ed.t("editor.plugins.save_settings")}
                  </button>
                </div>
              </div>
            {/if}
          </div>

          {#if selected.id === "claude-code"}
            {#each hookSnippets as snippet (snippet.agent)}
              <div class="section hook-box">
                <div class="hook-head">
                  <span class="sec-title">{ed.t(snippet.title)}</span>
                  <button class="btn tiny ghost" onclick={() => void copySnippet(snippet.agent, snippet.text)}>
                    {ed.t(copiedSnippet === snippet.agent ? "editor.plugins.copied" : "editor.plugins.copy_snippet")}
                  </button>
                </div>
                <p class="hint">{ed.t(snippet.hint)}</p>
                <pre class="snippet">{snippet.text}</pre>
              </div>
            {/each}
          {/if}
        </div>
      {/if}
    </div>
  {/if}

  {#snippet actions()}
    <button class="btn primary" onclick={onclose}>{ed.t("common.close")}</button>
  {/snippet}
</Dialog>

<style>
  .home {
    align-self: flex-start;
  }
  .top-row {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 12px;
    flex-wrap: wrap;
  }
  .intro {
    margin: 0;
    color: var(--muted);
    font-size: 12.5px;
  }
  .status-group {
    display: flex;
    align-items: center;
    gap: 8px;
  }
  .pill {
    display: inline-flex;
    align-items: center;
    gap: 5px;
    padding: 2px 8px;
    border-radius: 999px;
    font-size: 11px;
    font-weight: 550;
    color: var(--muted);
    background: var(--raised);
    border: 1px solid var(--border);
  }
  .pill.live {
    color: var(--ok);
    background: var(--ok-soft);
    border-color: color-mix(in srgb, var(--ok), transparent 72%);
  }
  .dot {
    width: 6px;
    height: 6px;
    border-radius: 50%;
    background: currentColor;
  }
  .empty {
    margin: 12px 0;
    color: var(--muted);
    font-size: 12.5px;
  }
  .layout {
    display: grid;
    grid-template-columns: 200px minmax(0, 1fr);
    gap: 14px;
    min-height: 300px;
  }
  .list {
    display: flex;
    flex-direction: column;
    gap: 6px;
  }
  .plugin-card {
    display: flex;
    flex-direction: column;
    gap: 4px;
    padding: 9px 11px;
    border-radius: 8px;
    border: 1px solid var(--border);
    background: var(--panel);
    text-align: left;
    cursor: pointer;
    transition: border-color 120ms var(--ease), background-color 120ms var(--ease);
  }
  .plugin-card:hover {
    border-color: var(--border-strong);
    background: var(--hover);
  }
  .plugin-card.active {
    border-color: var(--accent);
    background: var(--accent-soft);
  }
  .card-head {
    display: flex;
    align-items: baseline;
    justify-content: space-between;
    gap: 6px;
  }
  .name {
    font-size: 12.5px;
    font-weight: 600;
    color: var(--text);
  }
  .ver {
    font-family: var(--mono);
    font-size: 10.5px;
    color: var(--muted);
  }
  .meta {
    font-size: 11px;
    color: var(--muted);
  }
  .detail {
    display: flex;
    flex-direction: column;
    gap: 12px;
    padding: 12px 14px;
    border-radius: 10px;
    border: 1px solid var(--border);
    background: var(--panel);
  }
  .detail-head {
    display: flex;
    align-items: baseline;
    gap: 8px;
  }
  .detail-head h3 {
    margin: 0;
    font-size: 14px;
    font-weight: 650;
  }
  .desc {
    margin: 0;
    font-size: 12.5px;
    color: var(--muted);
    line-height: 1.45;
  }
  .section {
    display: flex;
    flex-direction: column;
    gap: 6px;
  }
  .sec-title {
    font-size: 11px;
    font-weight: 650;
    text-transform: uppercase;
    letter-spacing: 0.04em;
    color: var(--muted);
  }
  .chips {
    display: flex;
    flex-wrap: wrap;
    gap: 5px;
  }
  .chip {
    font-size: 11px;
    padding: 2px 8px;
    border-radius: 999px;
    background: var(--field);
    border: 1px solid var(--border);
    color: var(--text);
  }
  .form {
    display: flex;
    flex-direction: column;
    gap: 8px;
  }
  .check-row {
    display: flex;
    align-items: center;
    gap: 8px;
    font-size: 12.5px;
    cursor: pointer;
  }
  .mono {
    font-family: var(--mono);
    font-size: 11.5px;
  }
  .save-row {
    display: flex;
    justify-content: flex-start;
    padding-top: 2px;
  }
  .hook-box {
    padding-top: 8px;
    border-top: 1px solid var(--border);
  }
  .hook-head {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 8px;
  }
  .snippet {
    margin: 0;
    padding: 8px 10px;
    border-radius: 8px;
    background: var(--stage);
    border: 1px solid var(--border);
    font-family: var(--mono);
    font-size: 11px;
    line-height: 1.4;
    overflow-x: auto;
    max-height: 160px;
  }
  .btn.tiny {
    padding: 2px 7px;
    font-size: 11px;
    min-height: 22px;
  }
  @media (max-width: 640px) {
    .layout {
      grid-template-columns: 1fr;
    }
  }
</style>
