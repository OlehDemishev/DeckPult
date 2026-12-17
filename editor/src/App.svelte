<script lang="ts">
  import BoardOutline from "./lib/BoardOutline.svelte";
  import { BOARDS } from "./lib/boards";
  import { createTranslator, pickLocale } from "./lib/i18n";

  const locale = pickLocale(navigator.languages);
  const t = createTranslator(locale);

  document.documentElement.lang = locale;
  document.title = t("app.name");
</script>

<main>
  <h1>{t("app.name")}</h1>
  <p>{t("editor.placeholder")}</p>
  <ul>
    {#each BOARDS as board (board.id)}
      <li><BoardOutline {board} /></li>
    {/each}
  </ul>
</main>

<style>
  main {
    max-width: 60rem;
    margin: 0 auto;
    padding: 2rem;
  }
  ul {
    display: flex;
    flex-wrap: wrap;
    align-items: flex-end;
    gap: 2.5rem;
    padding: 0;
    list-style: none;
  }
</style>
