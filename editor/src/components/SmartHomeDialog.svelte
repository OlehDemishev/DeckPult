<script lang="ts">
  // The smart home: the user's devices, how to add one, and their page for the deck. What a device is connected through is
  // asked once, when it is added; after that all are alike.
  import { LAMP_PLUGIN, homeOrder, lampsFrom, usable, type HomeOrder, type Lamp } from "../lib/host/lamps";
  import type { MessageKey } from "../lib/i18n";
  import type { Editor } from "../lib/store/editor.svelte";
  import Dialog from "./Dialog.svelte";
  import LampWizard from "./LampWizard.svelte";

  let { ed, onclose }: { ed: Editor; onclose: () => void } = $props();

  const WAYS = ["matter", "home", "hub", "tuya", "ha"] as const;
  type Way = (typeof WAYS)[number];

  let settings = $state<Record<string, unknown>>({});
  let loaded = $state(false);
  let adding = $state(false);
  let way = $state<Way | null>(null);
  let code = $state("");
  let haUrl = $state("");
  let haToken = $state("");
  let placing = $state(false);
  let placed = $state<"added" | "extended" | "full" | "no_room" | "exists" | null>(null);

  const lamps = $derived<Lamp[]>(lampsFrom(settings));
  const choosing = $derived(adding || (loaded && lamps.length === 0));
  const text = (key: string) => (typeof settings[key] === "string" ? (settings[key] as string) : "");
  const status = $derived(way === "tuya" ? text("tuyaStatus") : way === "ha" ? text("haStatus") : way ? text("matterStatus") : "");
  const steps = $derived(way && way !== "tuya" ? ed.t(`editor.home.way.${way}.steps` as MessageKey).split("|") : []);

  async function refresh() {
    const s = await ed.getPluginSettings(LAMP_PLUGIN);
    // What the user is typing stays.
    if (!loaded) haUrl = typeof s.haUrl === "string" ? s.haUrl : "";
    settings = s;
    loaded = true;
  }

  $effect(() => {
    void ed.refreshPlugins();
    void refresh();
    const timer = setInterval(() => void refresh(), 1000);
    return () => clearInterval(timer);
  });

  async function save(changes: Record<string, unknown>): Promise<boolean> {
    const ok = await ed.savePluginSettings(LAMP_PLUGIN, changes, true);
    void refresh();
    return ok;
  }
  const give = (order: HomeOrder) => void save(homeOrder(order));

  async function addByCode() {
    if (await save({ matterPairingCode: code.trim() })) code = "";
  }

  async function connect() {
    if (await save({ haUrl: haUrl.trim(), haToken: haToken.trim() })) haToken = "";
  }

  async function place() {
    placing = true;
    const result = await ed.addSmartHome();
    placing = false;
    placed = result === "failed" ? null : result;
  }

  function send() {
    void ed.send();
    onclose();
  }
</script>

<Dialog title={ed.t("editor.home.title")} {onclose} wide>
  {#if !ed.pluginsConnected}
    <p class="hint">{ed.pluginHint || ed.t("editor.home.offline")}</p>
  {/if}

  <section>
    <div class="head">
      <h3>{ed.t("editor.home.devices")}</h3>
      {#if !choosing}
        <button class="btn small" onclick={() => (adding = true)}>+ {ed.t("editor.home.add")}</button>
      {/if}
    </div>
    {#if loaded && lamps.length === 0}
      <p class="hint">{ed.t("editor.home.none")}</p>
    {:else if lamps.length > 0}
      <ul class="lamps">
        {#each lamps as lamp (lamp.value)}
          <li>
            <input
              class="input"
              type="text"
              maxlength="40"
              aria-label={ed.t("editor.lamps.name")}
              value={lamp.label}
              onchange={(e) => {
                const name = e.currentTarget.value;
                give({ do: "rename", id: lamp.value, name });
                void ed.renameDevicePage(lamp.value, lamp.label, name);
              }}
            />
            <span class="state" class:ok={lamp.state === "online"}>{ed.t(`editor.lamps.state.${lamp.state}` as MessageKey)}</span>
            {#if lamp.source !== "ha"}
              <button class="btn tiny ghost" aria-label={ed.t("editor.lamps.remove", { name: lamp.label })} onclick={() => give({ do: "remove", id: lamp.value })}>×</button>
            {/if}
          </li>
        {/each}
      </ul>
    {/if}
  </section>

  {#if choosing}
    <section class="add">
      <div class="head">
        <h3>{way ? ed.t(`editor.home.way.${way}` as MessageKey) : ed.t("editor.home.what")}</h3>
        {#if way || lamps.length > 0}
          <button class="btn small ghost" onclick={() => (way ? (way = null) : (adding = false))}>← {ed.t("editor.home.back")}</button>
        {/if}
      </div>

      {#if !way}
        <div class="ways">
          {#each WAYS as w (w)}
            <button
              class="way"
              onclick={() => {
                adding = true;
                way = w;
              }}
            >
              <span class="name">{ed.t(`editor.home.way.${w}` as MessageKey)}</span>
              <span class="hint">{ed.t(`editor.home.way.${w}.hint` as MessageKey)}</span>
            </button>
          {/each}
        </div>
      {:else if way === "tuya"}
        <LampWizard {ed} {lamps} {status} onorder={() => void refresh()} />
      {:else}
        <ol>
          {#each steps as step (step)}<li>{step}</li>{/each}
        </ol>
        {#if way === "ha"}
          <div class="field">
            <label class="label" for="home-ha-url">{ed.t("plugin.smart-home.setting.haUrl.label")}</label>
            <input id="home-ha-url" class="input" type="text" autocomplete="off" spellcheck="false" placeholder={ed.t("plugin.smart-home.setting.haUrl.placeholder")} bind:value={haUrl} />
          </div>
          <div class="field">
            <label class="label" for="home-ha-token">{ed.t("plugin.smart-home.setting.haToken.label")}</label>
            <input id="home-ha-token" class="input" type="password" autocomplete="off" bind:value={haToken} />
          </div>
          <button class="btn primary small" disabled={!haUrl.trim() || !haToken.trim()} onclick={() => void connect()}>{ed.t("editor.home.connect")}</button>
        {:else}
          <div class="field">
            <label class="label" for="home-code">{ed.t("editor.home.code")}</label>
            <input id="home-code" class="input" type="text" autocomplete="off" spellcheck="false" placeholder={ed.t("plugin.smart-home.setting.matterPairingCode.placeholder")} bind:value={code} />
          </div>
          <button class="btn primary small" disabled={!code.trim()} onclick={() => void addByCode()}>{ed.t("editor.home.add_code")}</button>
        {/if}
        <p class="hint" role="status">{status}</p>
      {/if}
    </section>
  {/if}

  {#if placed}<p class="placed" role="status">{ed.t(`editor.home.page_${placed}`, { page: ed.t("preset.home-smart.title"), max: 32 })}</p>{/if}

  {#snippet actions()}
    <button class="btn" onclick={onclose}>{ed.t("common.close")}</button>
    {#if placed && placed !== "no_room"}
      <button class="btn primary" onclick={send}>{ed.t(ed.device?.connected ? "editor.send.button" : "editor.send.when_connected")}</button>
    {:else}
      <button class="btn primary" disabled={!ed.editable || placing || usable(lamps).length === 0} onclick={() => void place()}>{ed.t("editor.home.page")}</button>
    {/if}
  {/snippet}
</Dialog>

<style>
  section {
    display: flex;
    flex-direction: column;
    gap: 9px;
    align-items: stretch;
  }
  .add {
    margin-top: 16px;
    padding-top: 14px;
    border-top: 1px solid var(--border);
  }
  .add > .btn {
    align-self: flex-start;
  }
  .head {
    display: flex;
    align-items: center;
    justify-content: space-between;
    min-height: 28px;
  }
  h3 {
    margin: 0;
    font-size: 13.5px;
    font-weight: 650;
  }
  .hint {
    margin: 0;
  }
  .placed {
    margin: 14px 0 0;
    padding: 10px 12px;
    font-size: 12.5px;
    line-height: 1.45;
    border: 1px solid var(--accent);
    border-radius: 8px;
  }
  .lamps {
    margin: 0;
    padding: 0;
    list-style: none;
    border: 1px solid var(--border);
    border-radius: 8px;
  }
  .lamps li {
    display: grid;
    grid-template-columns: minmax(0, 1fr) auto 28px;
    align-items: center;
    gap: 10px;
    padding: 6px 8px;
  }
  .lamps li + li {
    border-top: 1px solid var(--border);
  }
  .state {
    font-size: 11.5px;
    color: var(--muted);
  }
  .state.ok {
    color: var(--ok);
  }
  .ways {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(220px, 1fr));
    gap: 8px;
  }
  .way {
    display: flex;
    flex-direction: column;
    gap: 3px;
    padding: 10px 12px;
    text-align: left;
    font: inherit;
    color: inherit;
    background: none;
    border: 1px solid var(--border);
    border-radius: 8px;
    cursor: pointer;
  }
  .way:hover {
    border-color: var(--accent);
  }
  .way .name {
    font-size: 13px;
    font-weight: 600;
  }
  ol {
    margin: 0;
    padding-left: 20px;
    display: flex;
    flex-direction: column;
    gap: 5px;
    font-size: 12.5px;
    line-height: 1.45;
    user-select: text;
  }
</style>
