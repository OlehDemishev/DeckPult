<script lang="ts">
  // Approval to open an application outside the usual folders (D-034). The host app knows which ones need it; for an
  // installed application nothing is shown.
  import type { Editor } from "../lib/store/editor.svelte";

  let { ed, app }: { ed: Editor; app: string } = $props();

  let state = $state<{ needed: boolean; approved: boolean }>({ needed: false, approved: false });

  $effect(() => {
    const wanted = app.trim();
    state = { needed: false, approved: false };
    if (!wanted) return;
    let current = true;
    // While typing, ask only about the finished text.
    const timer = setTimeout(async () => {
      const answer = await ed.appApproval("apps.approval", wanted);
      if (current && answer) state = answer;
    }, 200);
    return () => {
      current = false;
      clearTimeout(timer);
    };
  });

  async function set(method: "apps.approve" | "apps.revoke") {
    const wanted = app.trim();
    const answer = await ed.appApproval(method, wanted);
    if (answer && wanted === app.trim()) state = answer;
  }
</script>

{#if state.needed}
  <div class="allow-box" class:approved={state.approved}>
    <div class="allow-row">
      <span class="badge" class:ok={state.approved}>
        {ed.t(state.approved ? "editor.host.status_approved" : "editor.host.status_unapproved")}
      </span>
      {#if state.approved}
        <button class="btn small ghost" onclick={() => void set("apps.revoke")}>{ed.t("editor.host.revoke")}</button>
      {:else}
        <button class="btn small" onclick={() => void set("apps.approve")}>{ed.t("editor.host.approve")}</button>
      {/if}
    </div>
    <p class="hint">{ed.t("editor.host.app_approval_hint")}</p>
  </div>
{/if}

<style>
  .allow-box {
    padding: 8px 10px;
    border-radius: 8px;
    border: 1px solid rgba(245, 158, 11, 0.35);
    background: rgba(245, 158, 11, 0.08);
    display: flex;
    flex-direction: column;
    gap: 6px;
  }
  .allow-box.approved {
    border-color: rgba(16, 185, 129, 0.35);
    background: rgba(16, 185, 129, 0.08);
  }
  .allow-row {
    flex-wrap: wrap;
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 8px;
  }
  .badge {
    font-size: 11px;
    font-weight: 600;
    color: #f59e0b;
  }
  .badge.ok {
    color: #10b981;
  }
</style>
