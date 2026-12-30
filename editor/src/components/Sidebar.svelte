<script lang="ts">
  // Left column: the decks this computer knows (name, link, sync state) and the pages of the open deck.
  import { boardById, WEB_DECK } from "../lib/boards";
  import type { Device } from "../lib/bridge/types";
  import { MAX_PAGES, MAX_TEXT_BYTES, startPageId } from "../lib/model/doc";
  import { foldersTo, renamePage, setStartPage } from "../lib/model/commands";
  import type { Editor } from "../lib/store/editor.svelte";
  import Dialog from "./Dialog.svelte";
  import Menu from "./Menu.svelte";
  import SyncBadge from "./SyncBadge.svelte";
  import TextField from "./TextField.svelte";

  let { ed, oncopy }: { ed: Editor; oncopy: () => void } = $props();

  let renamingDeck = $state<string | null>(null);
  let deckName = $state("");
  let renamingPage = $state<number | null>(null);
  let confirmForget = $state<Device | null>(null);
  let confirmDelete = $state<number | null>(null);
  let dragPage = $state<number | null>(null);
  let dropPage = $state<number | null>(null);

  function linkText(d: Device): string {
    if (!d.connected || !d.link) return ed.t("editor.deck.offline");
    return ed.t(d.link === "usb" ? "link.usb" : d.link === "bluetooth" ? "link.bluetooth" : "link.wifi");
  }

  function startRenameDeck(d: Device) {
    renamingDeck = d.deviceId;
    deckName = d.name;
  }

  async function commitDeckName(d: Device) {
    const name = deckName.trim();
    renamingDeck = null;
    if (name !== d.name) await ed.renameDevice(d.deviceId, name);
  }

  const deckNameError = $derived(deckName.trim().length > 40 ? ed.t("editor.deck.name_too_long", { max: 40 }) : "");

  function pageKey(e: KeyboardEvent, i: number) {
    if (e.altKey && (e.key === "ArrowUp" || e.key === "ArrowDown")) {
      e.preventDefault();
      const to = i + (e.key === "ArrowUp" ? -1 : 1);
      ed.movePage(i, to);
      queueMicrotask(() => document.querySelector<HTMLElement>(`[data-page="${to}"]`)?.focus());
    } else if (e.key === "ArrowUp" || e.key === "ArrowDown") {
      e.preventDefault();
      const to = Math.max(0, Math.min((ed.doc?.pages.length ?? 1) - 1, i + (e.key === "ArrowUp" ? -1 : 1)));
      ed.selectPage(to);
      document.querySelector<HTMLElement>(`[data-page="${to}"]`)?.focus();
    } else if (e.key === "F2") {
      e.preventDefault();
      renamingPage = i;
    }
  }

  const deletingFolders = $derived(confirmDelete !== null && ed.doc ? foldersTo(ed.doc, ed.doc.pages[confirmDelete]?.pageId ?? "") : 0);
</script>

<nav class="sidebar" aria-label={ed.t("editor.sidebar.label")}>
  <section>
    <h2 class="heading">{ed.t("editor.decks.title")}</h2>
    {#if ed.devices.length === 0}
      <p class="empty">{ed.t("editor.decks.none")}</p>
    {/if}
    <ul class="list" role="listbox" aria-label={ed.t("editor.decks.title")}>
      {#each ed.devices as d (d.deviceId)}
        {@const board = boardById(d.boardId)}
        <li
          class="row deck"
          class:active={d.deviceId === ed.deviceId}
          role="option"
          aria-selected={d.deviceId === ed.deviceId}
        >
          {#if renamingDeck === d.deviceId}
            <div class="rename">
              <input
                class="input"
                class:invalid={!!deckNameError}
                aria-label={ed.t("editor.deck.rename_label")}
                bind:value={deckName}
                maxlength="60"
                onkeydown={(e) => {
                  if (e.key === "Enter" && !deckNameError) void commitDeckName(d);
                  if (e.key === "Escape") renamingDeck = null;
                }}
                onblur={() => {
                  if (!deckNameError) void commitDeckName(d);
                }}
                {@attach (el) => {
                  el.focus();
                  (el as HTMLInputElement).select();
                }}
              />
              <span class="hint" class:error={!!deckNameError}>{deckNameError || ed.t("editor.deck.rename_hint")}</span>
            </div>
          {:else}
            <button class="pick" onclick={() => void ed.selectDevice(d.deviceId)} ondblclick={() => startRenameDeck(d)}>
              <span class="shape" class:round={d.shape === "round"} class:portrait={d.deviceId === ed.deviceId && ed.screen ? ed.screen.height > ed.screen.width : d.height > d.width} aria-hidden="true"></span>
              <span class="text">
                <span class="name">{d.name}</span>
                <span class="sub" class:linked={d.connected}>
                  <span class="dot" class:on={d.connected}></span>
                  <span class="state">{linkText(d)}</span>{#if board && d.connected}<span class="board"> · {board.display.size_in}″</span>{/if}
                </span>
              </span>
              <SyncBadge {ed} sync={d.sync} compact />
            </button>
            <Menu
              label={ed.t("editor.deck.menu", { name: d.name })}
              items={[
                { label: ed.t("editor.deck.rename"), run: () => startRenameDeck(d) },
                { label: ed.t("editor.copy.menu"), run: () => { void ed.selectDevice(d.deviceId).then(oncopy); }, disabled: ed.devices.length < 2 },
                { label: ed.t("editor.deck.forget"), run: () => (confirmForget = d), danger: true, separator: true },
              ]}
            />
          {/if}
        </li>
      {/each}
    </ul>
  </section>

  {#if ed.doc && !ed.foreignFormat}
    <section class="pages">
      <div class="heading-row">
        <h2 class="heading">{ed.t("editor.pages.title")}</h2>
        <button
          class="btn ghost icon small"
          onclick={() => ed.addPage()}
          disabled={ed.doc.pages.length >= MAX_PAGES}
          aria-label={ed.t("editor.page.add")}
          title={ed.t("editor.page.add")}
        >
          <svg viewBox="0 0 16 16" width="14" height="14" aria-hidden="true"><path d="M8 3v10M3 8h10" stroke="currentColor" stroke-width="1.6" stroke-linecap="round" /></svg>
        </button>
      </div>
      <ul class="list" aria-label={ed.t("editor.pages.title")}>
        {#each ed.doc.pages as p, i (p.pageId ?? i)}
          {@const isStart = startPageId(ed.doc) === p.pageId}
          <li
            class="row page"
            class:active={i === ed.pageIndex}
            class:drop-above={dropPage === i && dragPage !== null && dragPage > i}
            class:drop-below={dropPage === i && dragPage !== null && dragPage < i}
            class:drop-into={ed.carry?.spot?.kind === "page" && ed.carry.spot.pageId === p.pageId && ed.carry.spot.ok}
            data-page-row={p.pageId}
            draggable={renamingPage !== i}
            ondragstart={(e) => {
              dragPage = i;
              e.dataTransfer?.setData("text/plain", String(i));
              if (e.dataTransfer) e.dataTransfer.effectAllowed = "move";
            }}
            ondragover={(e) => {
              if (dragPage === null) return;
              e.preventDefault();
              dropPage = i;
            }}
            ondragleave={() => {
              if (dropPage === i) dropPage = null;
            }}
            ondrop={(e) => {
              e.preventDefault();
              if (dragPage !== null && dragPage !== i) ed.movePage(dragPage, i);
              dragPage = dropPage = null;
            }}
            ondragend={() => (dragPage = dropPage = null)}
          >
            {#if renamingPage === i}
              <div class="rename">
                <TextField
                  {ed}
                  label={ed.t("editor.page.name")}
                  hideLabel
                  value={p.name ?? ""}
                  max={MAX_TEXT_BYTES}
                  autofocus
                  oncommit={(v) => {
                    renamingPage = null;
                    if (v !== (p.name ?? "")) ed.apply((doc) => renamePage(doc, i, v));
                  }}
                />
              </div>
            {:else}
              <button
                class="pick"
                data-page={i}
                aria-current={i === ed.pageIndex ? "page" : undefined}
                onclick={() => ed.selectPage(i)}
                ondblclick={() => (renamingPage = i)}
                onkeydown={(e) => pageKey(e, i)}
              >
                <span class="num" aria-hidden="true">{i + 1}</span>
                <span class="text">
                  <span class="name">{p.name || ed.t("editor.page.unnamed")}</span>
                  <span class="sub">{ed.t("editor.page.tiles", { n: (p.tiles ?? []).length })}</span>
                </span>
                {#if isStart}
                  <span class="start" title={ed.t("editor.page.is_start")}>
                    <svg viewBox="0 0 16 16" width="13" height="13" aria-label={ed.t("editor.page.is_start")} role="img"
                      ><path fill="currentColor" d="M2.5 7.2 8 2.5l5.5 4.7V13a.9.9 0 0 1-.9.9H9.8V10H6.2v3.9H3.4a.9.9 0 0 1-.9-.9V7.2Z" /></svg
                    >
                  </span>
                {/if}
              </button>
              <Menu
                label={ed.t("editor.page.menu", { name: p.name ?? "" })}
                items={[
                  { label: ed.t("editor.page.rename"), run: () => (renamingPage = i) },
                  { label: ed.t("editor.page.make_start"), run: () => ed.apply((doc) => setStartPage(doc, p.pageId ?? "")), disabled: isStart },
                  { label: ed.t("editor.page.duplicate"), run: () => ed.duplicatePage(i), disabled: ed.doc!.pages.length >= MAX_PAGES },
                  { label: ed.t("editor.page.move_up"), run: () => ed.movePage(i, i - 1), disabled: i === 0, separator: true },
                  { label: ed.t("editor.page.move_down"), run: () => ed.movePage(i, i + 1), disabled: i === ed.doc!.pages.length - 1 },
                  { label: ed.t("editor.page.delete"), run: () => (confirmDelete = i), danger: true, disabled: ed.doc!.pages.length <= 1, separator: true },
                ]}
              />
            {/if}
          </li>
        {/each}
      </ul>
      <p class="tip">{ed.t("editor.pages.tip")}</p>
    </section>
  {/if}
</nav>

{#if confirmForget}
  {@const d = confirmForget}
  {@const web = d.boardId === WEB_DECK}
  <Dialog title={ed.t("editor.deck.forget_title", { name: d.name })} onclose={() => (confirmForget = null)}>
    <p>{web ? ed.t("editor.deck.forget_web") : d.connected ? ed.t("editor.error.forget_connected") : ed.t("editor.deck.forget_text")}</p>
    {#snippet actions()}
      <button class="btn" onclick={() => (confirmForget = null)}>{ed.t("common.cancel")}</button>
      <button
        class="btn danger solid"
        disabled={d.connected && !web}
        onclick={() => {
          const deviceId = d.deviceId;
          confirmForget = null;
          void ed.forgetDevice(deviceId);
        }}>{ed.t("editor.deck.forget")}</button
      >
    {/snippet}
  </Dialog>
{/if}

{#if confirmDelete !== null && ed.doc}
  {@const i = confirmDelete}
  <Dialog title={ed.t("editor.page.delete_title", { name: ed.doc.pages[i]?.name ?? "" })} onclose={() => (confirmDelete = null)}>
    <p>{ed.t("editor.page.delete_text", { n: (ed.doc.pages[i]?.tiles ?? []).length })}</p>
    {#if deletingFolders > 0}
      <p class="hint warn">{ed.t("editor.page.delete_folders", { n: deletingFolders })}</p>
    {/if}
    {#snippet actions()}
      <button class="btn" onclick={() => (confirmDelete = null)}>{ed.t("common.cancel")}</button>
      <button
        class="btn danger solid"
        onclick={() => {
          const index = i;
          confirmDelete = null;
          ed.deletePage(index);
        }}>{ed.t("editor.page.delete")}</button
      >
    {/snippet}
  </Dialog>
{/if}

<style>
  .sidebar {
    display: flex;
    flex-direction: column;
    gap: 14px;
    padding: 12px 8px;
    border-right: 1px solid var(--border);
    background: var(--panel);
    overflow: auto;
  }
  .row.drop-into {
    background: var(--accent-soft);
    box-shadow: inset 0 0 0 1.5px var(--accent);
  }
  .heading {
    margin: 0 8px 6px;
    font-size: 11px;
    font-weight: 650;
    text-transform: uppercase;
    letter-spacing: 0.04em;
    color: var(--faint);
  }
  .heading-row {
    display: flex;
    align-items: center;
    justify-content: space-between;
    padding-right: 2px;
  }
  .heading-row .heading {
    margin-bottom: 0;
  }
  .list {
    margin: 0;
    padding: 0;
    list-style: none;
    display: flex;
    flex-direction: column;
    gap: 1px;
  }
  .row {
    position: relative;
    display: flex;
    align-items: center;
    gap: 2px;
    padding-right: 4px;
    border-radius: 8px;
    border: 1px solid transparent;
    transition:
      background-color 120ms var(--ease),
      border-color 120ms var(--ease);
  }
  .row:hover {
    background: var(--hover);
  }
  .row.active {
    background: var(--accent-soft);
    border-color: var(--accent-border);
  }
  .row :global(.trigger) {
    opacity: 0;
    transition: opacity 120ms var(--ease);
  }
  .row:hover :global(.trigger),
  .row.active :global(.trigger),
  .row :global(.trigger[aria-expanded="true"]),
  .row :global(.trigger:focus-visible) {
    opacity: 1;
  }
  .pick {
    flex: 1;
    min-width: 0;
    display: flex;
    align-items: center;
    gap: 9px;
    padding: 6px 4px 6px 8px;
    border: 0;
    background: transparent;
    text-align: left;
    border-radius: 7px;
  }
  .text {
    flex: 1;
    min-width: 0;
    display: flex;
    flex-direction: column;
  }
  .name {
    font-weight: 550;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .state {
    white-space: normal; /* two words go on two lines in a narrow window instead of being cut */
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .sub {
    display: flex;
    align-items: center;
    gap: 5px;
    font-size: 11.5px;
    color: var(--muted);
    white-space: nowrap;
    overflow: hidden;
  }
  /* If the size does not fit behind the connection, it goes to a second line, which is hidden. */
  .sub.linked {
    flex-wrap: wrap;
    line-height: 1.5;
    height: 1.5em;
  }
  .board {
    color: var(--faint);
  }
  .dot {
    width: 6px;
    height: 6px;
    border-radius: 50%;
    background: var(--faint);
    flex: none;
  }
  .dot.on {
    background: var(--ok);
    box-shadow: 0 0 0 2px var(--ok-soft);
  }
  .shape {
    flex: none;
    width: 26px;
    height: 17px;
    border: 2px solid var(--muted);
    border-radius: 4px;
    background: color-mix(in srgb, var(--muted), transparent 85%);
  }
  .shape.portrait {
    width: 15px;
    height: 22px;
    margin: 0 5px;
  }
  .shape.round {
    width: 21px;
    height: 21px;
    margin: 0 2px;
    border-radius: 50%;
  }
  .active .shape {
    border-color: var(--accent);
    background: var(--accent-soft);
  }
  .num {
    flex: none;
    width: 20px;
    height: 20px;
    display: grid;
    place-items: center;
    border-radius: 5px;
    background: var(--active);
    font-size: 11px;
    font-weight: 600;
    color: var(--muted);
    font-variant-numeric: tabular-nums;
  }
  .active .num {
    background: var(--accent);
    color: var(--accent-text);
  }
  .start {
    color: var(--accent);
    display: grid;
  }
  .rename {
    flex: 1;
    padding: 4px;
    display: flex;
    flex-direction: column;
    gap: 3px;
  }
  .page.drop-above::before,
  .page.drop-below::after {
    content: "";
    position: absolute;
    left: 6px;
    right: 6px;
    height: 2px;
    border-radius: 1px;
    background: var(--accent);
  }
  .page.drop-above::before {
    top: -1px;
  }
  .page.drop-below::after {
    bottom: -1px;
  }
  .empty,
  .tip {
    margin: 4px 8px;
    font-size: 11.5px;
    color: var(--faint);
  }
</style>
