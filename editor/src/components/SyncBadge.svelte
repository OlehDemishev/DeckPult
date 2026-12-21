<script lang="ts">
  // The sync state of a deck in a few words (docs/EDITOR.md, Sync).
  import type { Sync } from "../lib/bridge/types";
  import type { MessageKey } from "../lib/i18n";
  import type { Editor } from "../lib/store/editor.svelte";

  let { ed, sync, compact = false }: { ed: Editor; sync: Sync; compact?: boolean } = $props();

  const tone = $derived(
    sync.state === "synced" ? "ok" : sync.state === "conflict" || sync.state === "failed" ? "bad" : sync.state === "sending" || sync.state === "pulling" ? "busy" : sync.state === "none" ? "none" : "wait",
  );
  const text = $derived(
    sync.state === "sending" && sync.progress !== null
      ? ed.t("editor.sync.sending_progress", { percent: Math.round(sync.progress * 100) })
      : ed.t(`editor.sync.${sync.state}` as MessageKey),
  );
</script>

<span class="badge {tone}" class:compact title={text}>
  <span class="mark" aria-hidden="true"></span>
  <span class:visually-hidden={compact}>{text}</span>
</span>

<style>
  .badge {
    display: inline-flex;
    align-items: center;
    gap: 6px;
    font-size: 12px;
    color: var(--muted);
    white-space: nowrap;
  }
  .mark {
    width: 8px;
    height: 8px;
    border-radius: 50%;
    background: var(--faint);
    flex: none;
  }
  .ok .mark {
    background: var(--ok);
  }
  .wait .mark {
    background: var(--warn);
  }
  .bad .mark {
    background: var(--danger);
  }
  .bad {
    color: var(--danger);
  }
  .busy .mark {
    background: var(--accent);
    animation: pulse 1s ease-in-out infinite alternate;
  }
  .none .mark {
    background: transparent;
    border: 1.5px solid var(--faint);
  }
  @keyframes pulse {
    to {
      opacity: 0.35;
    }
  }
</style>
