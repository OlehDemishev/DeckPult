<script lang="ts">
  import ConflictDialog from "./components/ConflictDialog.svelte";
  import CopyDialog from "./components/CopyDialog.svelte";
  import Inspector from "./components/Inspector.svelte";
  import MockPanel from "./components/MockPanel.svelte";
  import PluginsDialog from "./components/PluginsDialog.svelte";
  import SmartHomeDialog from "./components/SmartHomeDialog.svelte";
  import PresetDialog from "./components/PresetDialog.svelte";
  import Preview from "./components/Preview.svelte";
  import Sidebar from "./components/Sidebar.svelte";
  import SyncBadge from "./components/SyncBadge.svelte";
  import Toasts from "./components/Toasts.svelte";
  import { boardById, WEB_DECK } from "./lib/boards";
  import type { MessageKey } from "./lib/i18n";
  import { Editor } from "./lib/store/editor.svelte";

  const ed = new Editor();
  void ed.init();

  let copying = $state(false);
  let pluginsOpen = $state(false);

  const mac = $derived(ed.platform === "macos");
  const mod = $derived(mac ? "⌘" : "Ctrl+");
  const sending = $derived(ed.sync.state === "sending");
  const progress = $derived(ed.sync.state === "sending" ? (ed.sync.progress ?? 0) : 0);
  const board = $derived(ed.device ? boardById(ed.device.boardId) : undefined);
  const errorIssues = $derived(ed.issues.filter((i) => i.level === "error").length);
  const linkLabel = $derived.by(() => {
    const d = ed.device;
    if (!d) return "";
    if (!d.connected || !d.link) return ed.t("editor.deck.offline");
    return ed.t(d.link === "usb" ? "link.usb" : d.link === "bluetooth" ? "link.bluetooth" : "link.wifi");
  });

  const sendLabel = $derived.by(() => {
    if (!ed.device) return ed.t("editor.send.button");
    if (sending) return ed.t("editor.send.sending");
    return ed.device.connected ? ed.t("editor.send.button") : ed.t("editor.send.when_connected");
  });

  /** Changes go to the deck on their own (D-093); the button is for what is still waiting. */
  const needsSend = $derived(!ed.sendSoon && ["none", "draft", "failed"].includes(ed.sync.state));

  const syncNote = $derived.by(() => {
    const s = ed.sync;
    if (s.state === "failed" && s.error) return ed.t(`editor.sync.error.${s.error}` as MessageKey);
    if (s.state === "pending") return ed.t("editor.sync.pending_note");
    if (s.state === "conflict") return ed.t("editor.sync.conflict_note");
    return "";
  });

  function typing(e: KeyboardEvent): boolean {
    const el = e.target as HTMLElement | null;
    if (!el) return false;
    return el.isContentEditable || ["INPUT", "TEXTAREA", "SELECT"].includes(el.tagName) || el.getAttribute("role") === "textbox";
  }

  function onKey(e: KeyboardEvent) {
    if (document.querySelector("dialog[open]")) return;
    const cmd = mac ? e.metaKey : e.ctrlKey;
    const k = e.key.toLowerCase();
    if (cmd && k === "z" && !typing(e)) {
      e.preventDefault();
      if (e.shiftKey) ed.redo();
      else ed.undo();
      return;
    }
    if (cmd && k === "y" && !mac && !typing(e)) {
      e.preventDefault();
      ed.redo();
      return;
    }
    if (cmd && e.key === "Enter") {
      e.preventDefault();
      void ed.send();
      return;
    }
    if (typing(e) || !ed.editable) return;
    if (cmd && k === "c" && ed.selectedTile) {
      e.preventDefault();
      ed.copySelected();
    } else if (cmd && k === "x" && ed.selectedTile) {
      e.preventDefault();
      ed.cutSelected();
    } else if (cmd && k === "v" && ed.clipboard) {
      e.preventDefault();
      ed.paste();
    } else if (cmd && k === "d" && ed.selectedTile) {
      e.preventDefault();
      ed.duplicateSelected();
    } else if ((e.key === "Delete" || e.key === "Backspace") && ed.selectedTile) {
      e.preventDefault();
      ed.deleteSelected();
    } else if (e.key === "Escape" && ed.selectedKey) {
      ed.select(null);
    }
  }
</script>

<svelte:window onkeydown={onKey} />

{#if !ed.ready}
  <div class="splash" aria-busy="true"></div>
{:else if ed.startupError}
  <div class="empty-state">
    <h1>{ed.t("editor.startup.failed")}</h1>
    <p>{ed.startupError}</p>
  </div>
{:else}
  <div class="app">
    <header class="toolbar">
      <div class="left">
        {#if ed.device}
          <div class="title">
            <span class="deck">{ed.device.name}</span>
            {#if board}<span class="board">{board.name}</span>{/if}
            <span class="link-pill" class:live={ed.device.connected}>
              <span class="link-dot" aria-hidden="true"></span>
              <span>{linkLabel}</span>
            </span>
          </div>
        {/if}
      </div>
      <div class="center">
        <button class="btn ghost icon" disabled={!ed.canUndo} onclick={() => ed.undo()} aria-label={ed.t("editor.undo")} title="{ed.t('editor.undo')} ({mod}Z)">
          <svg viewBox="0 0 16 16" width="16" height="16" aria-hidden="true"><path d="M5.5 3.5 2.5 6.5l3 3M3 6.5h6.5a4 4 0 0 1 0 8H7" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round" /></svg>
        </button>
        <button class="btn ghost icon" disabled={!ed.canRedo} onclick={() => ed.redo()} aria-label={ed.t("editor.redo")} title="{ed.t('editor.redo')} ({mac ? '⇧⌘Z' : 'Ctrl+Y'})">
          <svg viewBox="0 0 16 16" width="16" height="16" aria-hidden="true"><path d="m10.5 3.5 3 3-3 3M13 6.5H6.5a4 4 0 0 0 0 8H9" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round" /></svg>
        </button>
        {#if ed.doc && !ed.foreignFormat && ed.screen}
          <span class="tool-sep" aria-hidden="true"></span>
          <button
            class="btn small rotate-btn"
            disabled={!ed.editable}
            onclick={() => ed.turnClockwise()}
            aria-label={ed.t("editor.rotation.rotate_cw")}
            title={ed.t("editor.rotation.rotate_cw")}
          >
            <svg viewBox="0 0 16 16" width="14" height="14" aria-hidden="true">
              <path d="M13 8a5 5 0 1 1-1.4-3.5L13 6M13 2.5V6H9.5" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round" />
            </svg>
            <span class="deg">{ed.rotation}°</span>
          </button>
          <button class="btn small" disabled={!ed.editable} onclick={() => (ed.presetsOpen = true)}>
            {ed.t("editor.presets.button")}
          </button>
          <button class="btn small" onclick={() => (ed.smartHomeOpen = true)}>
            {ed.t("editor.home.button")}
          </button>
          <button class="btn small" onclick={() => (pluginsOpen = true)}>
            {ed.t("editor.plugins.button")}
          </button>
        {/if}
      </div>
      <div class="right">
        {#if ed.device}
          <span class="save-state" aria-live="polite">
            {#if ed.saving}
              {ed.t("editor.save.saving")}
            {/if}
          </span>
          <SyncBadge {ed} sync={ed.sync} />
          {#if ed.sync.state === "conflict"}
            <button class="btn" onclick={() => (ed.conflictOpen = true)}>{ed.t("editor.conflict.resolve")}</button>
          {:else if needsSend || sending}
            <button
              class="btn primary send"
              class:busy={sending}
              disabled={!ed.doc || ed.foreignFormat || sending || ed.sync.state === "pulling"}
              onclick={() => void ed.send()}
              title="{sendLabel} ({mod}{mac ? '↩' : 'Enter'})"
              aria-describedby={errorIssues ? "send-blocked" : undefined}
            >
              {#if sending}<span class="bar" style:transform="scaleX({progress})"></span>{/if}
              <span class="label">{sendLabel}</span>
            </button>
          {/if}
        {/if}
      </div>
    </header>

    {#if syncNote || ed.saveError || (errorIssues && ed.doc)}
      <div
        class="notice"
        class:bad={!!ed.saveError || ed.sync.state === "failed" || ed.sync.state === "conflict" || errorIssues > 0}
        role="status"
      >
        {#if errorIssues && ed.doc}
          <span id="send-blocked">{ed.t("editor.send.fix_first", { n: errorIssues })}</span>
        {:else if ed.saveError}
          <!-- Here and not in the toolbar, which cuts long texts off. -->
          <span>{ed.saveError}</span>
        {:else}
          <span>{syncNote}</span>
        {/if}
      </div>
    {/if}

    <div class="body">
      <Sidebar {ed} oncopy={() => (copying = true)} />

      <main class="main">
        {#if !ed.device}
          <div class="empty-state">
            <h1>{ed.t("editor.empty.no_deck_title")}</h1>
            <p>{ed.t("editor.empty.no_deck_text")}</p>
          </div>
        {:else if ed.loading}
          <div class="empty-state" aria-busy="true"><p>{ed.t("editor.empty.loading")}</p></div>
        {:else if !ed.doc}
          <div class="empty-state">
            <h1>{ed.t("editor.empty.no_layout_title")}</h1>
            <p>{ed.t(ed.device.boardId === WEB_DECK ? "editor.empty.no_layout_web" : ed.device.connected ? "editor.empty.no_layout_connected" : "editor.empty.no_layout_text")}</p>
            <div class="row">
              <button class="btn primary" onclick={() => ed.createLayout()}>{ed.t("editor.empty.create")}</button>
              <button class="btn" onclick={() => (ed.presetsOpen = true)}>{ed.t("editor.presets.button")}</button>
              {#if ed.devices.length > 1}
                <button class="btn" onclick={() => (copying = true)}>{ed.t("editor.copy.menu")}</button>
              {/if}
            </div>
          </div>
        {:else if ed.foreignFormat}
          <div class="empty-state">
            <h1>{ed.t("editor.empty.foreign_title")}</h1>
            <p>{ed.t("editor.empty.foreign_text")}</p>
          </div>
        {:else if ed.page && ed.screen}
          <div class="crumbs">
            {#if ed.trail.length}
              <button class="btn small ghost" onclick={() => ed.goBack()}>← {ed.t("editor.preview.back", { name: ed.doc.pages[ed.trail[ed.trail.length - 1]!]?.name ?? "" })}</button>
            {/if}
            <span class="page-name">{ed.page.name || ed.t("editor.page.unnamed")}</span>
            <span class="meta">
              {ed.t(`editor.mode.${ed.mode}` as MessageKey)}{#if ed.mode === "grid"}{" · "}{ed.grid.cols} × {ed.grid.rows}{/if}
            </span>
            {#if ed.device.usbHid === false && ed.device.boardId !== WEB_DECK}
              <span class="chip" title={ed.t("device.usb_hid_unavailable")}>{ed.t("editor.deck.ble_only")}</span>
            {/if}
            {#if ed.device.firmwareMismatch}
              <span class="chip">{ed.t("device.update_needed", { name: ed.device.name })}</span>
            {/if}
            <span class="spacer"></span>
            <button class="btn small" onclick={() => ed.addTile()} disabled={(ed.page.tiles ?? []).length >= 64}>+ {ed.t("editor.tile.add")}</button>
          </div>
          <Preview {ed} />
          <div class="footer">
            <div class="stage-pill">
              <button
                class="pill-action"
                disabled={!ed.editable}
                onclick={() => ed.turnClockwise()}
                title={ed.t("editor.rotation.rotate_cw")}
                aria-label={ed.t("editor.rotation.rotate_cw")}
              >
                <svg viewBox="0 0 16 16" width="12" height="12" aria-hidden="true">
                  <path d="M13 8a5 5 0 1 1-1.4-3.5L13 6M13 2.5V6H9.5" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round" />
                </svg>
                <span>{ed.rotation}°</span>
              </button>
              <span class="pill-sep" aria-hidden="true"></span>
              <span>{ed.mode === "grid" ? `${ed.grid.cols}×${ed.grid.rows}` : ed.t(`editor.mode.${ed.mode}` as MessageKey)}</span>
              <span class="pill-sep" aria-hidden="true"></span>
              <span class="mono">{ed.screen.width}×{ed.screen.height}</span>
            </div>
            <span class="hint">{ed.t(ed.ordered ? "editor.preview.hint_ordered" : "editor.preview.hint_grid")}</span>
          </div>
        {/if}
      </main>

      {#if ed.doc && !ed.foreignFormat && ed.page}
        <Inspector {ed} />
      {:else}
        <aside class="inspector-empty"></aside>
      {/if}
    </div>
  </div>

  {#if ed.conflictOpen}
    <ConflictDialog {ed} onclose={() => (ed.conflictOpen = false)} />
  {/if}
  {#if copying}
    <CopyDialog {ed} onclose={() => (copying = false)} />
  {/if}
  {#if ed.presetsOpen && ed.device && !ed.loading && !ed.foreignFormat}
    <PresetDialog {ed} onclose={() => (ed.presetsOpen = false)} />
  {/if}
  {#if pluginsOpen}
    <PluginsDialog
      {ed}
      onclose={() => (pluginsOpen = false)}
      onhome={() => {
        pluginsOpen = false;
        ed.smartHomeOpen = true;
      }}
    />
  {/if}
  {#if ed.smartHomeOpen}
    <SmartHomeDialog {ed} onclose={() => (ed.smartHomeOpen = false)} />
  {/if}
  <Toasts {ed} />
  <MockPanel {ed} />
{/if}

<style>
  .app {
    height: 100vh;
    display: flex;
    flex-direction: column;
    min-width: 900px;
    min-height: 560px;
  }
  .toolbar {
    flex: none;
    height: 48px;
    display: grid;
    /* The state and the send button keep their words; the deck's name gives way. */
    grid-template-columns: minmax(0, 1fr) auto minmax(max-content, 1fr);
    align-items: center;
    gap: 12px;
    padding: 0 12px 0 16px;
    border-bottom: 1px solid var(--border);
    background: var(--toolbar);
  }
  .tool-sep {
    width: 1px;
    height: 16px;
    background: var(--border-strong);
    margin: 0 2px;
  }
  .rotate-btn {
    padding: 0 9px;
    font-family: var(--mono);
    font-size: 11.5px;
    font-variant-numeric: tabular-nums;
  }
  .link-pill {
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
    white-space: nowrap;
  }
  .link-pill.live {
    color: var(--ok);
    background: var(--ok-soft);
    border-color: color-mix(in srgb, var(--ok), transparent 72%);
  }
  .link-dot {
    width: 6px;
    height: 6px;
    border-radius: 50%;
    background: currentColor;
  }
  .left,
  .right,
  .center {
    display: flex;
    align-items: center;
    gap: 8px;
    min-width: 0;
  }
  .right {
    justify-content: flex-end;
  }
  .title {
    display: flex;
    align-items: center;
    gap: 8px;
    min-width: 0;
  }
  .deck {
    font-weight: 650;
    font-size: 14px;
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .board {
    /* Takes only what the deck's own name leaves: any shrink at all would already cut that name to "…". */
    flex: 1 1 0;
    min-width: 0;
    max-width: max-content;
    color: var(--faint);
    font-size: 12px;
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .save-state {
    font-size: 12px;
    color: var(--faint);
  }
  .send {
    position: relative;
    overflow: hidden;
    min-width: 132px;
  }
  .send .bar {
    position: absolute;
    inset: 0;
    background: rgb(255 255 255 / 0.25);
    transform-origin: left;
    transition: transform 240ms var(--ease);
  }
  .send .label {
    position: relative;
    color: inherit; /* app.css gives .label the muted colour of field names */
  }
  .send.busy:disabled {
    opacity: 1;
  }
  .notice {
    flex: none;
    padding: 6px 16px;
    font-size: 12px;
    background: var(--warn-soft);
    border-bottom: 1px solid var(--border);
  }
  .notice.bad {
    background: var(--danger-soft);
  }
  .body {
    flex: 1;
    min-height: 0;
    display: grid;
    grid-template-columns: 232px minmax(0, 1fr) 312px;
  }
  .main {
    min-width: 0;
    min-height: 0;
    display: flex;
    flex-direction: column;
    background: var(--stage);
  }
  .crumbs {
    flex: none;
    display: flex;
    align-items: center;
    gap: 10px;
    padding: 10px 16px 0;
    min-height: 40px;
  }
  .spacer {
    flex: 1;
  }
  .page-name {
    font-weight: 650;
  }
  .meta {
    color: var(--faint);
    font-size: 12px;
  }
  .chip {
    font-size: 11px;
    padding: 2px 8px;
    border-radius: 10px;
    background: var(--warn-soft);
    color: var(--text);
  }
  .footer {
    flex: none;
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: 6px;
    padding: 4px 16px 12px;
    text-align: center;
  }
  .stage-pill {
    display: inline-flex;
    align-items: center;
    gap: 8px;
    padding: 4px 12px 4px 6px;
    border-radius: 999px;
    background: color-mix(in srgb, var(--toolbar), transparent 8%);
    border: 1px solid var(--border-strong);
    color: var(--muted);
    font-size: 11.5px;
    box-shadow: var(--shadow);
  }
  .pill-action {
    display: inline-flex;
    align-items: center;
    gap: 5px;
    padding: 2px 8px;
    border: 0;
    border-radius: 999px;
    background: var(--hover);
    color: var(--text);
    font-family: var(--mono);
    font-size: 11.5px;
    font-variant-numeric: tabular-nums;
    cursor: pointer;
    transition: background-color 120ms var(--ease);
  }
  .pill-action:hover:not(:disabled) {
    background: var(--accent-soft);
    color: var(--accent);
  }
  .pill-action:disabled {
    opacity: 0.45;
    cursor: default;
  }
  .pill-sep {
    width: 1px;
    height: 11px;
    background: var(--border-strong);
  }
  .mono {
    font-family: var(--mono);
    font-variant-numeric: tabular-nums;
  }
  .inspector-empty {
    border-left: 1px solid var(--border);
    background: var(--panel);
  }
  .empty-state {
    margin: auto;
    max-width: 380px;
    padding: 40px 20px;
    text-align: center;
    display: flex;
    flex-direction: column;
    gap: 8px;
    align-items: center;
  }
  .empty-state h1 {
    margin: 0;
    font-size: 16px;
    font-weight: 650;
  }
  .empty-state p {
    margin: 0;
    color: var(--muted);
  }
  .row {
    display: flex;
    gap: 8px;
    margin-top: 8px;
  }
  .splash {
    height: 100vh;
    background: var(--stage);
  }
  @media (max-width: 1080px) {
    .body {
      grid-template-columns: 200px minmax(0, 1fr) 280px;
    }
  }
  @media (max-width: 960px) {
    .body {
      grid-template-columns: 200px minmax(0, 1fr) 264px;
    }
  }
</style>
