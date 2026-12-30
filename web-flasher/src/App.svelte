<script lang="ts">
  import { createTranslator, LOCALES, pickLocale, type Locale, type MessageKey } from "../../editor/src/lib/i18n";
  import { loadBoards, loadImage, type Board } from "./boards";
  import { install, PORT_FILTERS, type Problem, type State } from "./install";

  const LANGUAGES: Record<Locale, string> = { en: "English", de: "Deutsch", uk: "Українська" };
  const PROBLEMS: Record<Problem, MessageKey> = {
    no_answer: "board.failed.no_answer",
    port_busy: "web.port_busy",
    wrong_chip: "board.failed.wrong_chip",
    small_flash: "board.failed.small_flash",
    no_image: "web.no_image",
    interrupted: "board.failed.interrupted",
  };

  // Only secure pages (https or localhost) have it, and only some browsers.
  const supported = "serial" in navigator;

  let locale = $state(pickLocale(navigator.languages));
  let boards = $state<Board[]>([]);
  let listFailed = $state(false);
  let chosen = $state("");
  let status = $state<State>({ step: "idle" });

  const t = $derived(createTranslator(locale));
  const running = $derived(!["idle", "done", "failed"].includes(status.step));
  const progress = $derived.by(() => {
    switch (status.step) {
      case "loading": return t("web.loading");
      case "checking": return t("board.checking");
      case "erasing": return t("board.erasing");
      case "writing": return t("board.writing", { percent: status.percent });
      default: return "";
    }
  });

  $effect(() => {
    document.documentElement.lang = locale;
    document.title = t("web.title");
  });

  if (supported) {
    loadBoards().then(
      (list) => (boards = list),
      () => (listFailed = true),
    );
  }

  async function start() {
    const board = boards.find(({ id }) => id === chosen);
    if (!board || running) return;
    let port: SerialPort;
    try {
      port = await navigator.serial.requestPort({ filters: PORT_FILTERS });
    } catch {
      return; // the user closed the browser's list
    }
    await install(board, port, loadImage, (next) => (status = next));
  }

  function keepOpen(event: BeforeUnloadEvent) {
    if (running) event.preventDefault();
  }
</script>

<svelte:window onbeforeunload={keepOpen} />

<main>
  <header>
    <h1>{t("web.title")}</h1>
    <select aria-label={t("web.language")} bind:value={locale}>
      {#each LOCALES as code (code)}<option value={code}>{LANGUAGES[code]}</option>{/each}
    </select>
  </header>
  <p class="lead">{t("web.explain")}</p>

  {#if !supported}
    <p class="note" role="alert">{t("web.unsupported")}</p>
  {:else if listFailed}
    <p class="note" role="alert">{t("web.no_boards")}</p>
  {:else if running}
    <section class="card" aria-live="polite">
      <h2>{progress}</h2>
      <progress max="100" value={status.step === "writing" ? status.percent : undefined} aria-label={t("web.title")}></progress>
      <p>{t("board.keep_cable")}</p>
    </section>
  {:else if status.step === "done"}
    <section class="card" role="status">
      <h2 class="ok">{t("board.done")}</h2>
      <p>{t("web.next")}</p>
      <button onclick={() => (status = { step: "idle" })}>{t("web.another")}</button>
    </section>
  {:else}
    {#if status.step === "failed"}
      <div class="note" role="alert">
        <p>{t(PROBLEMS[status.problem])}</p>
        {#if status.problem === "no_answer" || status.problem === "interrupted"}<p>{t("board.boot_button")}</p>{/if}
      </div>
    {/if}
    <fieldset>
      <legend>{t("board.which")}</legend>
      {#each boards as board (board.id)}
        <label class="card">
          <input type="radio" name="board" value={board.id} bind:group={chosen} />
          <span>{board.name}</span>
        </label>
      {/each}
    </fieldset>
    <p>{t("board.cable")}</p>
    <p class="warning"><strong>{t("board.warning")}</strong> {t("web.already_deck")}</p>
    <button class="primary" disabled={!chosen} onclick={start}>
      {t(status.step === "failed" ? "board.again" : "board.install")}
    </button>
    <p class="hint">{t("web.port")}</p>
  {/if}
</main>
