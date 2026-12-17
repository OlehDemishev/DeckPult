<script lang="ts">
  import { type BoardProfile, outlineSize } from "./boards";

  let { board }: { board: BoardProfile } = $props();
  const size = $derived(outlineSize(board));
</script>

<figure>
  <div
    class="screen"
    class:round={board.display.shape === "round"}
    style:width="{size.width}px"
    style:height="{size.height}px"
    role="img"
    aria-label={board.name}
  ></div>
  <figcaption>{board.name}</figcaption>
</figure>

<style>
  figure {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: 0.75rem;
    margin: 0;
  }
  .screen {
    border: 2px solid var(--outline);
    border-radius: 6px;
    background: var(--screen);
  }
  .round {
    border-radius: 50%;
  }
  figcaption {
    max-width: 14rem;
    font-size: 0.85rem;
    text-align: center;
    color: var(--muted);
  }
</style>
