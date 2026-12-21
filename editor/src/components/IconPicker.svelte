<script lang="ts">
  // Choose an icon: a built-in symbol (drawn by the deck in one colour), one from the bundled library, or an own
  // picture (PNG, JPEG, WebP, SVG; button or drag and drop). Library icons and pictures become icon files (icon.put).
  import { ICON_SIZE } from "../lib/geometry/screen";
  import type { MessageKey } from "../lib/i18n";
  import { ACCEPT_ATTR, type ConvertedIcon, convertFile, convertSvgText, isAccepted } from "../lib/icons/convert";
  import { type Library, iconSvg, loadLibrary, search, svgDataUrl } from "../lib/icons/lucide";
  import { BRAND_SYMBOLS, SYMBOL_NAMES, symbolGlyph } from "../lib/icons/symbols";
  import { SWATCHES, css } from "../lib/geometry/colors";
  import type { Editor } from "../lib/store/editor.svelte";
  import Dialog from "./Dialog.svelte";

  let {
    ed,
    current,
    initialFile = null,
    onpick,
    onclose,
  }: { ed: Editor; current?: string; initialFile?: File | null; onpick: (iconId: string) => void; onclose: () => void } = $props();

  type Tab = "symbols" | "library" | "picture";
  const startTab = (): Tab => (initialFile ? "picture" : current?.startsWith("i-") ? "picture" : "symbols");
  let tab = $state<Tab>(startTab());
  let query = $state("");
  let lib = $state<Library | null>(null);
  let libError = $state(false);
  let limit = $state(180);
  let color = $state(0xe6ebf0);
  let converted = $state<ConvertedIcon | null>(null);
  let convertError = $state("");
  let busy = $state(false);
  let dragOver = $state(false);
  let fileInput: HTMLInputElement | undefined = $state();

  const box = $derived(ICON_SIZE[ed.screen?.screenClass ?? "medium"]);
  const symbolMatches = $derived(
    SYMBOL_NAMES.filter((n) => {
      const q = query.trim().toLowerCase();
      return !q || n.includes(q) || ed.t(`editor.symbol.${n}` as MessageKey).toLowerCase().includes(q);
    }),
  );
  const libMatches = $derived(lib ? search(lib, query) : []);

  $effect(() => {
    if (tab === "library" && !lib && !libError)
      loadLibrary()
        .then((l) => (lib = l))
        .catch(() => (libError = true));
  });

  $effect(() => {
    if (initialFile) void takeFile(initialFile);
  });

  async function takeFile(file: File) {
    tab = "picture";
    convertError = "";
    converted = null;
    if (!isAccepted(file)) {
      convertError = ed.t("editor.icon.wrong_type");
      return;
    }
    busy = true;
    try {
      converted = await convertFile(file, box);
    } catch {
      convertError = ed.t("editor.icon.unreadable");
    } finally {
      busy = false;
    }
  }

  async function useConverted() {
    if (!converted) return;
    busy = true;
    const id = await ed.putIcon(converted.file);
    busy = false;
    if (id) onpick(id);
  }

  async function pickLibrary(name: string) {
    if (!lib) return;
    busy = true;
    try {
      const svg = iconSvg(lib.nodes[name]!, css(color));
      const icon = await convertSvgText(svg, box);
      const id = await ed.putIcon(icon.file);
      if (id) onpick(id);
    } catch {
      ed.toast(ed.t("editor.icon.unreadable"), "error");
    } finally {
      busy = false;
    }
  }

  function onDrop(e: DragEvent) {
    e.preventDefault();
    dragOver = false;
    const file = e.dataTransfer?.files[0];
    if (file) void takeFile(file);
  }

  const tabs: Tab[] = ["symbols", "library", "picture"];
</script>

<Dialog title={ed.t("editor.icon.title")} {onclose} wide>
  <div class="segmented" role="tablist" aria-label={ed.t("editor.icon.title")}>
    {#each tabs as t (t)}
      <button role="tab" aria-selected={tab === t} onclick={() => (tab = t)}>{ed.t(`editor.icon.tab.${t}` as MessageKey)}</button>
    {/each}
  </div>

  {#if tab !== "picture"}
    <input
      class="input"
      type="search"
      placeholder={ed.t("editor.icon.search")}
      aria-label={ed.t("editor.icon.search")}
      bind:value={query}
      oninput={() => (limit = 180)}
    />
  {/if}

  {#if tab === "symbols"}
    <p class="hint">{ed.t("editor.icon.symbols_hint")}</p>
    <div class="grid" role="listbox" aria-label={ed.t("editor.icon.tab.symbols")}>
      {#each symbolMatches as n (n)}
        <button
          class="cellbtn"
          class:current={current === `sym:${n}`}
          role="option"
          aria-selected={current === `sym:${n}`}
          title={ed.t(`editor.symbol.${n}` as MessageKey)}
          aria-label={ed.t(`editor.symbol.${n}` as MessageKey)}
          onclick={() => onpick(`sym:${n}`)}
        >
          <span class="glyph" class:brand={BRAND_SYMBOLS.has(n)}>{symbolGlyph(`sym:${n}`)}</span>
        </button>
      {:else}
        <p class="hint">{ed.t("editor.icon.nothing_found")}</p>
      {/each}
    </div>
  {:else if tab === "library"}
    <div class="lib-bar">
      <span class="label">{ed.t("editor.icon.library_color")}</span>
      <div class="swatches">
        {#each [0xe6ebf0, 0x14181d, ...SWATCHES.slice(0, 8)] as c (c)}
          <button class="swatch" style:background={css(c)} aria-label={css(c)} aria-pressed={color === c} onclick={() => (color = c)}></button>
        {/each}
      </div>
    </div>
    {#if libError}
      <p class="hint error">{ed.t("editor.icon.library_failed")}</p>
    {:else if !lib}
      <p class="hint">{ed.t("editor.icon.loading")}</p>
    {:else}
      <div class="grid lib" role="listbox" aria-label={ed.t("editor.icon.tab.library")} aria-busy={busy}>
        {#each libMatches.slice(0, limit) as name (name)}
          <button class="cellbtn" role="option" aria-selected="false" title={name} aria-label={name} disabled={busy} onclick={() => void pickLibrary(name)}>
            <img src={svgDataUrl(iconSvg(lib.nodes[name]!, css(color === 0x14181d ? 0x14181d : color)))} alt="" width="24" height="24" loading="lazy" />
          </button>
        {:else}
          <p class="hint">{ed.t("editor.icon.nothing_found")}</p>
        {/each}
      </div>
      {#if libMatches.length > limit}
        <button class="btn small more" onclick={() => (limit += 360)}>{ed.t("editor.icon.more", { n: libMatches.length - limit })}</button>
      {/if}
      <p class="hint">{ed.t("editor.icon.library_credit")}</p>
    {/if}
  {:else}
    <div
      class="drop"
      class:over={dragOver}
      role="region"
      aria-label={ed.t("editor.icon.drop")}
      ondragover={(e) => {
        e.preventDefault();
        dragOver = true;
      }}
      ondragleave={() => (dragOver = false)}
      ondrop={onDrop}
    >
      {#if converted}
        <div class="result">
          <div class="checker" style:width="{Math.max(96, box * 1.5)}px" style:height="{Math.max(96, box * 1.5)}px">
            <img src={converted.previewUrl} alt={ed.t("editor.icon.preview")} width={converted.image.width} height={converted.image.height} />
          </div>
          <p class="hint">{ed.t("editor.icon.converted", { w: converted.image.width, h: converted.image.height, colors: converted.image.palette.length, bytes: converted.file.length })}</p>
        </div>
      {:else}
        <p class="big">{busy ? ed.t("editor.icon.converting") : ed.t("editor.icon.drop")}</p>
        <p class="hint">{ed.t("editor.icon.formats", { size: box })}</p>
      {/if}
      {#if convertError}<p class="hint error" role="alert">{convertError}</p>{/if}
      <input
        bind:this={fileInput}
        class="visually-hidden"
        type="file"
        accept={ACCEPT_ATTR}
        tabindex="-1"
        onchange={(e) => {
          const f = (e.currentTarget as HTMLInputElement).files?.[0];
          if (f) void takeFile(f);
          (e.currentTarget as HTMLInputElement).value = "";
        }}
      />
      <button class="btn" onclick={() => fileInput?.click()}>{ed.t("editor.icon.choose_file")}</button>
    </div>
  {/if}

  {#snippet actions()}
    <button class="btn" onclick={onclose}>{ed.t("common.cancel")}</button>
    {#if tab === "picture"}
      <button class="btn primary" disabled={!converted || busy} onclick={() => void useConverted()}>{ed.t("editor.icon.use")}</button>
    {/if}
  {/snippet}
</Dialog>

<style>
  .grid {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(46px, 1fr));
    gap: 4px;
    overflow: auto;
    align-content: start;
    min-height: 120px;
    flex: 1;
  }
  .cellbtn {
    aspect-ratio: 1;
    display: grid;
    place-items: center;
    border: 1px solid transparent;
    border-radius: 8px;
    background: var(--bezel);
    color: #e6ebf0;
    transition:
      transform 120ms var(--ease),
      border-color 120ms var(--ease);
  }
  .cellbtn:hover {
    border-color: var(--accent);
  }
  .cellbtn:active {
    transform: scale(0.95);
  }
  .cellbtn.current {
    border-color: var(--accent);
    box-shadow: 0 0 0 2px var(--accent-soft);
  }
  .glyph {
    font-family: "Deck Symbols";
    font-weight: 900;
    font-size: 20px;
  }
  .glyph.brand {
    font-family: "Deck Brands";
    font-weight: 400;
  }
  .lib .cellbtn {
    background: #181c23;
  }
  .lib-bar {
    display: flex;
    align-items: center;
    gap: 10px;
  }
  .swatches {
    display: flex;
    gap: 5px;
    flex-wrap: wrap;
  }
  .swatch {
    width: 20px;
    height: 20px;
    padding: 0;
    border-radius: 50%;
    border: 1px solid var(--border-strong);
  }
  .swatch[aria-pressed="true"] {
    box-shadow:
      0 0 0 2px var(--raised),
      0 0 0 4px var(--accent);
  }
  .more {
    align-self: center;
  }
  .drop {
    flex: 1;
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: 10px;
    min-height: 260px;
    border: 2px dashed var(--border-strong);
    border-radius: 12px;
    text-align: center;
    padding: 20px;
    transition:
      border-color 120ms var(--ease),
      background-color 120ms var(--ease);
  }
  .drop.over {
    border-color: var(--accent);
    background: var(--accent-soft);
  }
  .big {
    margin: 0;
    font-size: 14px;
    font-weight: 550;
  }
  .result {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: 8px;
  }
  .checker {
    display: grid;
    place-items: center;
    border-radius: 10px;
    background: repeating-conic-gradient(#d8d8dc 0% 25%, #f4f4f6 0% 50%) 50% / 14px 14px;
  }
  .checker img {
    image-rendering: pixelated;
    transform: scale(1);
  }
</style>
