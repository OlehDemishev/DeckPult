<script lang="ts">
  // Which plugin action a tile runs, and its parameters (D-060). For tiles pressed and, with `dial`, for tiles turned.
  import type { HostAction, PluginField, PluginManifest } from "../lib/bridge/types";
  import { listFrom } from "../lib/host/lamps";
  import { defaultParams, paramsFor } from "../lib/host/plugins";
  import type { Editor } from "../lib/store/editor.svelte";

  type Binding = Extract<HostAction, { kind: "plugin" }>;
  let {
    ed,
    binding,
    current,
    onchange,
    dial = false,
  }: { ed: Editor; binding: Binding; current: () => Binding; onchange: (next: Binding) => void; dial?: boolean } = $props();

  const actionsOf = (p: PluginManifest | undefined) => (p?.actions ?? []).filter((a) => !dial || a.supportsEncoder);
  const plugins = $derived((ed.plugins ?? []).filter((p) => actionsOf(p).length > 0));
  const plugin = $derived(plugins.find((p) => p.id === binding.pluginId) ?? plugins[0]);
  const action = $derived(actionsOf(plugin).find((a) => a.id === binding.actionId) ?? actionsOf(plugin)[0]);

  // Options that only the plugin knows, such as the lamps it found.
  let settings = $state<Record<string, unknown>>({});
  const asksPlugin = $derived(action?.params.some((f) => f.optionsFrom) ? plugin?.id : undefined);
  $effect(() => {
    const id = asksPlugin;
    if (!id) return;
    let gone = false;
    void ed.getPluginSettings(id).then((s) => {
      if (!gone) settings = s;
    });
    return () => {
      gone = true;
    };
  });

  function pickPlugin(pluginId: string) {
    const first = actionsOf(plugins.find((p) => p.id === pluginId))[0];
    onchange({ kind: "plugin", pluginId, actionId: first?.id ?? "", params: defaultParams(first, dial) });
  }

  function pickAction(actionId: string) {
    const act = actionsOf(plugin).find((a) => a.id === actionId);
    // What both actions ask for stays: the same lamp, now its colour.
    const kept = Object.fromEntries(Object.entries(current().params).filter(([k]) => paramsFor(act, dial).some((f) => f.key === k)));
    onchange({ kind: "plugin", pluginId: plugin?.id ?? "", actionId, params: { ...defaultParams(act, dial), ...kept } });
  }

  function setParam(field: PluginField, value: unknown) {
    const cur = current();
    onchange({ ...cur, params: { ...cur.params, [field.key]: value } });
  }
</script>

{#if plugins.length === 0}
  <div class="plugin-empty">
    <p class="hint">{ed.pluginHint}</p>
    <button class="btn small" onclick={() => void ed.refreshPlugins()}>{ed.t("editor.plugins.refresh")}</button>
  </div>
{:else}
  <div class="field">
    <label class="label" for="host-plugin-pick">{ed.t("editor.plugins.plugin_label")}</label>
    <select id="host-plugin-pick" class="select" value={binding.pluginId} onchange={(e) => pickPlugin(e.currentTarget.value)}>
      {#each plugins as p (p.id)}
        <option value={p.id}>{ed.pluginText(p.name)}</option>
      {/each}
    </select>
  </div>
  <div class="field">
    <label class="label" for="host-plugin-action">{ed.t("editor.plugins.action_label")}</label>
    <select id="host-plugin-action" class="select" value={binding.actionId} onchange={(e) => pickAction(e.currentTarget.value)}>
      {#each actionsOf(plugin) as act (act.id)}
        <option value={act.id}>{ed.pluginText(act.name)}</option>
      {/each}
    </select>
    {#if action?.description}<p class="hint">{ed.pluginText(action.description)}</p>{/if}
  </div>

  {#each paramsFor(action, dial) as field (field.key)}
    {@const id = `plugin-param-${field.key}`}
    {@const val = binding.params[field.key] ?? field.defaultValue ?? (field.type === "boolean" ? false : "")}
    <div class="field">
      {#if field.type === "boolean"}
        <label class="check-row">
          <input {id} type="checkbox" checked={Boolean(val)} onchange={(e) => setParam(field, e.currentTarget.checked)} />
          <span>{ed.pluginText(field.label)}</span>
        </label>
      {:else}
        <label class="label" for={id}>{ed.pluginText(field.label)}</label>
        {#if field.type === "select"}
          {@const listed = field.optionsFrom ? listFrom(settings[field.optionsFrom]) : []}
          {@const options = [...(field.options ?? []).map((o) => ({ value: o.value, label: ed.pluginText(o.label) })), ...listed]}
          <select {id} class="select" value={String(val)} onchange={(e) => setParam(field, e.currentTarget.value)}>
            {#if !options.some((o) => o.value === String(val))}
              <option value={String(val)}>{val ? String(val) : ed.t("editor.plugins.choose")}</option>
            {/if}
            {#each options as o (o.value)}
              <option value={o.value}>{o.label}</option>
            {/each}
          </select>
          {#if field.optionsFrom && listed.length === 0}<p class="hint">{ed.t("editor.plugins.nothing_to_choose")}</p>{/if}
        {:else if field.type === "textarea"}
          <textarea {id} class="input" rows="3" value={String(val)} placeholder={ed.pluginText(field.placeholder)} oninput={(e) => setParam(field, e.currentTarget.value)}></textarea>
        {:else}
          <input
            {id}
            class="input"
            type={field.type}
            value={String(val)}
            placeholder={ed.pluginText(field.placeholder)}
            oninput={(e) => setParam(field, field.type === "number" ? Number(e.currentTarget.value) : e.currentTarget.value)}
          />
        {/if}
      {/if}
    </div>
  {/each}
{/if}

<style>
  .plugin-empty {
    display: flex;
    flex-direction: column;
    align-items: flex-start;
    gap: 8px;
  }
  .check-row {
    display: flex;
    align-items: center;
    gap: 8px;
    font-size: 12.5px;
    cursor: pointer;
  }
</style>
