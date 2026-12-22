<script lang="ts">
  // Adds Tuya lamps (LSC and others) step by step (D-067): find them on the network, then get their keys. A key typed here
  // goes to the plugin once and never comes back.
  import { LAMP_PLUGIN, tuyaOrder, type Lamp, type TuyaOrder } from "../lib/host/lamps";
  import type { MessageKey } from "../lib/i18n";
  import type { Editor } from "../lib/store/editor.svelte";

  let { ed, lamps, status, onorder }: { ed: Editor; lamps: Lamp[]; status: string; onorder: () => void } = $props();

  let region = $state("eu");
  let accessId = $state("");
  let accessSecret = $state("");
  let handId = $state("");
  let handKey = $state("");
  let handIp = $state("");

  const keyless = $derived(lamps.filter((l) => l.state === "no_key"));
  const REGIONS = ["eu", "eu-west", "us", "us-east", "in", "cn"];
  const STEPS = ["app", "project", "link", "copy"];

  async function give(order: TuyaOrder): Promise<boolean> {
    const ok = await ed.savePluginSettings(LAMP_PLUGIN, tuyaOrder(order), true);
    onorder();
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

  <div class="row">
    <button class="btn small" onclick={() => void give({ do: "search" })}>{ed.t("editor.lamps.search")}</button>
    <span class="hint" role="status">{status}</span>
  </div>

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
