<script lang="ts">
  // The selected tile: look (label, icon, colour) and what it does.
  import type { MessageKey } from "../lib/i18n";
  import { type ActionKind, type LookTarget, actionKind, setActionKind, setLook, setSteps, updateTile } from "../lib/model/commands";
  import { MAX_TEXT_BYTES, findPage, placeOf, stepsOf, setField, tileKind } from "../lib/model/doc";
  import { KIND, type Tile } from "../lib/model/types";
  import { symbolGlyph } from "../lib/icons/symbols";
  import type { Editor } from "../lib/store/editor.svelte";
  import ColorField from "./ColorField.svelte";
  import HostActionEditor from "./HostActionEditor.svelte";
  import { defaultParams } from "../lib/host/plugins";
  import IconPicker from "./IconPicker.svelte";
  import PluginBinding from "./PluginBinding.svelte";
  import StepsEditor from "./StepsEditor.svelte";
  import TextField from "./TextField.svelte";
  import WidgetEncoderEditor from "./WidgetEncoderEditor.svelte";

  let { ed, tile }: { ed: Editor; tile: Tile } = $props();

  let picking = $state(false);
  let droppedFile = $state<File | null>(null);
  let iconDrag = $state(false);

  const key = $derived(tile.keyId ?? "");
  const kind = $derived(actionKind(tile));
  const editable = $derived(ed.isEditable(tile));
  const look = $derived<LookTarget>(kind === "toggle" && ed.showOnState ? "on" : "off");
  const source = $derived(look === "on" ? (tile.toggleOn ?? {}) : tile);
  const place = $derived(placeOf(tile));
  const otherPages = $derived((ed.doc?.pages ?? []).filter((_, i) => i !== ed.pageIndex));

  function change(fn: (t: Tile) => Tile, coalesce?: string) {
    ed.apply((doc) => updateTile(doc, ed.pageIndex, key, fn), coalesce ? { coalesce: `${key}:${coalesce}` } : {});
  }

  function setKind(k: ActionKind) {
    change((t) => setActionKind(t, k, otherPages[0]?.pageId ?? ""));
    if (k !== "toggle") ed.showOnState = false;
  }

  const kinds: ActionKind[] = ["keys", "host", "folder", "back", "toggle", "widget", "encoder", "none"];
  const pageId = $derived(ed.page?.pageId ?? "");
  const isHostToggle = $derived(
    kind === "toggle" &&
      (tile.hidActions?.length ?? 0) === 0 &&
      (tile.toggleOn?.hidActions?.length ?? 0) === 0 &&
      ed.hostBinding(pageId, key)?.kind === "toggle",
  );

  function setToggleTarget(target: "hid" | "host") {
    if (target === "host") {
      // Clear HID actions on both states so the firmware sends KeyEvent and lets the host drive toggle_state.
      change((t) => setSteps(setSteps(t, "off", []), "on", []));
      if (ed.hostBinding(pageId, key)?.kind !== "toggle") {
        ed.setHostBinding(pageId, key, { kind: "toggle", onSteps: [], offSteps: [] });
      }
    } else {
      if (ed.hostBinding(pageId, key)?.kind === "toggle") ed.setHostBinding(pageId, key, null);
      if ((tile.hidActions?.length ?? 0) === 0) {
        change((t) => setSteps(t, "off", [{ action: { hotkey: {} }, delayMs: 0 }]));
      }
    }
  }
  // A folder tile can show live values, such as a level or a calendar; the tap stays the folder's (D-057).
  const live = $derived.by(() => {
    const b = ed.hostBinding(pageId, key);
    return b?.kind === "plugin" ? b : null;
  });
  function setLive(on: boolean) {
    const plugin = (ed.plugins ?? []).find((p) => p.actions.some((a) => a.isWidget));
    const action = plugin?.actions.find((a) => a.isWidget);
    if (!on) ed.setHostBinding(pageId, key, null);
    else if (plugin && action) ed.setHostBinding(pageId, key, { kind: "plugin", pluginId: plugin.id, actionId: action.id, params: defaultParams(action) });
  }
  const iconId = $derived(source.iconId);
  const glyph = $derived(symbolGlyph(iconId));

  const kindName = $derived.by(() => {
    const k = tileKind(tile);
    const names: Record<number, MessageKey> = { [KIND.host]: "editor.tile.kind_host", [KIND.widget]: "editor.tile.kind_widget", [KIND.encoder]: "editor.tile.kind_encoder" };
    return ed.t(names[k] ?? "editor.tile.kind_unknown");
  });
</script>

<div class="section-head">
  <h2>{ed.t("editor.inspector.tile")}</h2>
  <span class="meta">{ed.grid && !ed.ordered ? ed.t("editor.tile.place", { col: place.col + 1, row: place.row + 1, w: place.colSpan, h: place.rowSpan }) : ""}</span>
</div>

{#if !editable}
  <div class="locked" role="note">
    <strong>{kindName}</strong>
    <p>{ed.t("editor.tile.locked")}</p>
    {#if tile.label}<p class="hint">{ed.t("editor.tile.label")}: {tile.label}</p>{/if}
  </div>
  <div class="actions">
    <button class="btn small" onclick={() => ed.duplicateSelected()}>{ed.t("editor.tile.duplicate")}</button>
    <button class="btn small danger" onclick={() => ed.deleteSelected()}>{ed.t("editor.tile.delete")}</button>
  </div>
{:else}
  {#if kind === "toggle"}
    <div class="segmented" role="tablist" aria-label={ed.t("editor.toggle.state")}>
      <button role="tab" aria-selected={look === "off"} onclick={() => (ed.showOnState = false)}>{ed.t("editor.toggle.off")}</button>
      <button role="tab" aria-selected={look === "on"} onclick={() => (ed.showOnState = true)}>{ed.t("editor.toggle.on")}</button>
    </div>
    <p class="hint">{ed.t(look === "on" ? "editor.toggle.on_hint" : "editor.toggle.off_hint")}</p>
  {/if}

  <TextField
    {ed}
    label={ed.t("editor.tile.label")}
    value={source.label ?? ""}
    max={MAX_TEXT_BYTES}
    placeholder={ed.t("editor.tile.label_placeholder")}
    oninput={(v) => change((t) => setLook(t, look, "label", v), `label-${look}`)}
  />

  <div class="field">
    <span class="label">{ed.t("editor.tile.icon")}</span>
    <div
      class="icon-row"
      class:over={iconDrag}
      role="group"
      aria-label={ed.t("editor.tile.icon")}
      ondragover={(e) => {
        if (e.dataTransfer?.types.includes("Files")) {
          e.preventDefault();
          iconDrag = true;
        }
      }}
      ondragleave={() => (iconDrag = false)}
      ondrop={(e) => {
        e.preventDefault();
        iconDrag = false;
        const f = e.dataTransfer?.files[0];
        if (f) {
          droppedFile = f;
          picking = true;
        }
      }}
    >
      <button class="icon-well" onclick={() => (picking = true)} aria-label={ed.t("editor.icon.change")}>
        {#if glyph}
          <span class="glyph">{glyph}</span>
        {:else if iconId}
          <img src={ed.iconUrl(iconId)} alt="" />
        {:else}
          <span class="none">{ed.t("editor.icon.none")}</span>
        {/if}
      </button>
      <div class="icon-tools">
        <button class="btn small" onclick={() => (picking = true)}>{ed.t("editor.icon.choose")}</button>
        {#if iconId}
          <button class="btn small ghost" onclick={() => change((t) => setLook(t, look, "iconId", undefined))}>{ed.t("editor.icon.remove")}</button>
        {/if}
        <span class="hint">{ed.t("editor.icon.drop_here")}</span>
      </div>
    </div>
  </div>

  <ColorField {ed} value={source.bgColor} onchange={(v) => change((t) => setLook(t, look, "bgColor", v))} />

  <hr />

  <div class="field">
    <label class="label" for="action-kind">{ed.t("editor.action.title")}</label>
    <select id="action-kind" class="select" value={kind} onchange={(e) => setKind((e.currentTarget as HTMLSelectElement).value as ActionKind)}>
      {#each kinds as k (k)}
        <option value={k} disabled={k === "folder" && otherPages.length === 0}>{ed.t(`editor.action.kind.${k}` as MessageKey)}</option>
      {/each}
    </select>
  </div>

  {#if kind === "keys"}
    <StepsEditor {ed} steps={stepsOf(tile)} coalesce="{key}:steps" onchange={(s, c) => ed.apply((doc) => updateTile(doc, ed.pageIndex, key, (t) => setSteps(t, "off", s)), c ? { coalesce: c } : {})} />
  {:else if kind === "host"}
    <HostActionEditor {ed} {tile} />
  {:else if kind === "toggle"}
    <div class="segmented small" role="radiogroup" aria-label={ed.t("editor.toggle.mode")}>
      <button role="radio" aria-checked={!isHostToggle} onclick={() => setToggleTarget("hid")}>
        {ed.t("editor.toggle.mode_keys")}
      </button>
      <button role="radio" aria-checked={isHostToggle} onclick={() => setToggleTarget("host")}>
        {ed.t("editor.toggle.mode_host")}
      </button>
    </div>
    {#if isHostToggle}
      <WidgetEncoderEditor {ed} {tile} mode="hostToggle" toggleSide={look} />
    {:else}
      <p class="hint">{ed.t(look === "on" ? "editor.toggle.sends_on" : "editor.toggle.sends_off")}</p>
      <StepsEditor
        {ed}
        steps={stepsOf(source)}
        coalesce="{key}:steps-{look}"
        onchange={(s, c) => ed.apply((doc) => updateTile(doc, ed.pageIndex, key, (t) => setSteps(t, look, s)), c ? { coalesce: c } : {})}
      />
    {/if}
  {:else if kind === "widget"}
    <WidgetEncoderEditor {ed} {tile} mode="widget" />
  {:else if kind === "encoder"}
    <WidgetEncoderEditor {ed} {tile} mode="encoder" />
  {:else if kind === "folder"}
    <div class="field">
      <label class="label" for="target">{ed.t("editor.action.target")}</label>
      <select id="target" class="select" value={tile.targetPageId} onchange={(e) => change((t) => setField(t, "targetPageId", (e.currentTarget as HTMLSelectElement).value))}>
        {#if tile.targetPageId && ed.doc && findPage(ed.doc, tile.targetPageId) < 0}
          <option value={tile.targetPageId}>{ed.t("editor.action.target_missing")}</option>
        {/if}
        {#each otherPages as p (p.pageId)}
          <option value={p.pageId}>{p.name || p.pageId}</option>
        {/each}
      </select>
    </div>
    <button class="btn small" onclick={() => ed.openFolder(tile)}>{ed.t("editor.action.open_folder")}</button>
  {:else if kind === "back"}
    <p class="hint">{ed.t("editor.action.back_hint")}</p>
  {:else}
    <p class="hint">{ed.t("editor.action.none_hint")}</p>
  {/if}

  {#if kind === "folder" || kind === "back"}
    <label class="live">
      <input type="checkbox" checked={live !== null} disabled={!live && !(ed.plugins ?? []).length} onchange={(e) => setLive((e.currentTarget as HTMLInputElement).checked)} />
      {ed.t("editor.folder.live")}
    </label>
    <p class="hint">{ed.t("editor.folder.live_hint")}</p>
    {#if live}
      <PluginBinding {ed} binding={live} current={() => live!} onchange={(next) => ed.setHostBinding(pageId, key, next)} />
    {/if}
  {/if}

  <hr />
  <div class="actions">
    <button class="btn small" onclick={() => ed.duplicateSelected()}>{ed.t("editor.tile.duplicate")}</button>
    <button class="btn small" onclick={() => ed.copySelected()}>{ed.t("editor.tile.copy")}</button>
    <button class="btn small danger" onclick={() => ed.deleteSelected()}>{ed.t("editor.tile.delete")}</button>
  </div>
{/if}

{#if picking}
  <IconPicker
    {ed}
    current={iconId}
    initialFile={droppedFile}
    onclose={() => {
      picking = false;
      droppedFile = null;
    }}
    onpick={(id) => {
      picking = false;
      droppedFile = null;
      change((t) => setLook(t, look, "iconId", id));
    }}
  />
{/if}

<style>
  .live {
    display: flex;
    align-items: center;
    gap: 8px;
  }
  .icon-row {
    display: flex;
    gap: 10px;
    align-items: center;
    padding: 4px;
    margin: -4px;
    border-radius: 10px;
    border: 1.5px dashed transparent;
  }
  .icon-row.over {
    border-color: var(--accent);
    background: var(--accent-soft);
  }
  .icon-well {
    flex: none;
    width: 56px;
    height: 56px;
    display: grid;
    place-items: center;
    border-radius: 10px;
    border: 1px solid var(--border);
    background: #181c23;
    color: #e6ebf0;
    padding: 4px;
  }
  .icon-well img {
    max-width: 100%;
    max-height: 100%;
    image-rendering: auto;
  }
  .glyph {
    font-family: "Deck Symbols";
    font-weight: 400;
    font-size: 24px;
  }
  .none {
    font-size: 10px;
    color: #7d8994;
  }
  .icon-tools {
    display: flex;
    flex-wrap: wrap;
    gap: 4px;
    align-items: center;
  }
  .icon-tools .hint {
    width: 100%;
  }
  .locked {
    padding: 10px 12px;
    border-radius: 8px;
    background: var(--field-soft);
    border: 1px solid var(--border);
  }
  .locked p {
    margin: 4px 0 0;
  }
  .actions {
    display: flex;
    gap: 6px;
    flex-wrap: wrap;
  }
</style>
