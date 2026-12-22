<script lang="ts">
  // Adds Tuya lamps (LSC and others) to the smart-home plugin step by step (D-067): find them on the network, get their
  // keys, name them. A key typed here goes to the plugin once and never comes back.
  import { LAMP_PLUGIN, lampOrder, lampsFrom, type Lamp, type LampOrder } from "../lib/host/lamps";
  import type { MessageKey } from "../lib/i18n";
  import type { Editor } from "../lib/store/editor.svelte";

  let { ed }: { ed: Editor } = $props();

  let lamps = $state<Lamp[]>([]);
  let status = $state("");
  let region = $state("eu");
  let accessId = $state("");
  let accessSecret = $state("");
  let handId = $state("");
  let handKey = $state("");
  let handIp = $state("");

  const keyless = $derived(lamps.filter((l) => !l.hasKey));
  const REGIONS = ["eu", "eu-west", "us", "us-east", "in", "cn"];
  const STEPS = ["app", "project", "link", "copy"];

  async function refresh() {
    const s = await ed.getPluginSettings(LAMP_PLUGIN);
    lamps = lampsFrom(s);
    status = typeof s.tuyaStatus === "string" ? s.tuyaStatus : "";
  }

  $effect(() => {
    void refresh();
    const timer = setInterval(() => void refresh(), 1000);
    return () => clearInterval(timer);
  });

  async function give(order: LampOrder): Promise<boolean> {
    const ok = await ed.savePluginSettings(LAMP_PLUGIN, lampOrder(order), true);
    void refresh();
    return ok;
  }

  async function fetchKeys() {
    if (await give({ do: "fetch", accessId: accessId.trim(), accessSecret: accessSecret.trim(), region })) accessId = accessSecret = "";
  }

  async function addByHand() {
    if (await give({ do: "add", id: handId.trim(), key: handKey.trim(), ip: handIp.trim() })) handId = handKey = handIp = "";
  }
</script>

<div class="wizard">
  <span class="sec-title">{ed.t("editor.lamps.title")}</span>
  <p class="hint">{ed.t("editor.lamps.matter")}</p>

  <div class="row">
    <button class="btn small" onclick={() => void give({ do: "search" })}>{ed.t("editor.lamps.search")}</button>
    <span class="hint" role="status">{status}</span>
  </div>

  {#if lamps.length > 0}
    <ul class="lamps">
      {#each lamps as lamp (lamp.value)}
        <li>
          <input
            class="input"
            type="text"
            maxlength="40"
            aria-label={ed.t("editor.lamps.name")}
            value={lamp.label}
            onchange={(e) => void give({ do: "rename", id: lamp.value, name: e.currentTarget.value })}
          />
          <span class="state" class:ok={lamp.state === "online"}>{ed.t(`editor.lamps.state.${lamp.state}` as MessageKey)}</span>
          <span class="meta">{[lamp.ip, lamp.version && `v${lamp.version}`].filter(Boolean).join(" · ")}</span>
          <button class="btn tiny ghost" aria-label={ed.t("editor.lamps.remove", { name: lamp.label })} onclick={() => void give({ do: "remove", id: lamp.value })}>×</button>
        </li>
      {/each}
    </ul>
  {/if}

  <details>
    <summary>{ed.t("editor.lamps.fetch.title")}</summary>
    <p class="hint">{ed.t("editor.lamps.fetch.why")}</p>
    <ol>
      {#each STEPS as step (step)}<li>{ed.t(`editor.lamps.fetch.${step}` as MessageKey)}</li>{/each}
    </ol>
    <div class="field">
      <label class="label" for="lamp-region">{ed.t("editor.lamps.region")}</label>
      <select id="lamp-region" class="select" bind:value={region}>
        {#each REGIONS as r (r)}<option value={r}>{ed.t(`editor.lamps.region.${r}` as MessageKey)}</option>{/each}
      </select>
    </div>
    <div class="field">
      <label class="label" for="lamp-access-id">Access ID</label>
      <input id="lamp-access-id" class="input mono" type="text" autocomplete="off" spellcheck="false" bind:value={accessId} />
    </div>
    <div class="field">
      <label class="label" for="lamp-access-secret">Access Secret</label>
      <input id="lamp-access-secret" class="input mono" type="password" autocomplete="off" bind:value={accessSecret} />
    </div>
    <p class="hint">{ed.t("editor.lamps.fetch.once")}</p>
    <button class="btn primary small" disabled={!accessId.trim() || !accessSecret.trim()} onclick={() => void fetchKeys()}>{ed.t("editor.lamps.fetch.button")}</button>
  </details>

  <details>
    <summary>{ed.t("editor.lamps.hand.title")}</summary>
    <p class="hint">{ed.t("editor.lamps.hand.hint")}</p>
    <div class="field">
      <label class="label" for="lamp-id">{ed.t("editor.lamps.id")}</label>
      <input id="lamp-id" class="input mono" type="text" list="lamp-ids" autocomplete="off" spellcheck="false" bind:value={handId} />
      <datalist id="lamp-ids">
        {#each keyless as l (l.value)}<option value={l.value}>{l.ip}</option>{/each}
      </datalist>
    </div>
    <div class="field">
      <label class="label" for="lamp-key">{ed.t("editor.lamps.key")}</label>
      <input id="lamp-key" class="input mono" type="password" autocomplete="off" bind:value={handKey} />
    </div>
    <div class="field">
      <label class="label" for="lamp-ip">{ed.t("editor.lamps.ip")}</label>
      <input id="lamp-ip" class="input mono" type="text" autocomplete="off" placeholder="192.168.1.50" bind:value={handIp} />
    </div>
    <button class="btn primary small" disabled={!handId.trim() || !handKey.trim()} onclick={() => void addByHand()}>{ed.t("editor.lamps.hand.button")}</button>
  </details>
</div>

<style>
  .wizard {
    display: flex;
    flex-direction: column;
    gap: 10px;
    padding-top: 10px;
    border-top: 1px solid var(--border);
  }
  .sec-title {
    font-size: 11px;
    font-weight: 650;
    text-transform: uppercase;
    letter-spacing: 0.04em;
    color: var(--muted);
  }
  .hint {
    margin: 0;
  }
  .row {
    display: flex;
    align-items: center;
    gap: 10px;
  }
  .row .btn {
    flex: none;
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
    grid-template-columns: minmax(0, 1fr) auto auto auto;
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
  .meta {
    font-family: var(--mono);
    font-size: 10.5px;
    color: var(--muted);
  }
  .mono {
    font-family: var(--mono);
    font-size: 11.5px;
  }
  details {
    border: 1px solid var(--border);
    border-radius: 8px;
    padding: 8px 11px;
  }
  details[open] {
    display: flex;
    flex-direction: column;
    gap: 9px;
  }
  details > .field,
  details > .hint {
    margin-top: 8px;
  }
  summary {
    font-size: 12.5px;
    font-weight: 600;
    cursor: pointer;
  }
  ol {
    margin: 8px 0 0;
    padding-left: 20px;
    display: flex;
    flex-direction: column;
    gap: 5px;
    font-size: 12.5px;
    line-height: 1.45;
    user-select: text;
  }
  details > .btn {
    margin-top: 10px;
  }
</style>
