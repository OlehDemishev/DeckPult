// Claude Code plugin (D-062): local hook server for PreToolUse Confirm/Cancel/Stop + session status + AI Hub Bar limits.
import { readFile } from "node:fs/promises";
import { homedir } from "node:os";
import { join } from "node:path";
import type { DeckPultPlugin, KeyActionEvent, PluginContext, PluginManifest } from "../../plugin-host/src/sdk.js";
import { Approvals, sessionId, toolRequest, type ApprovalOptions } from "./approvals.js";
import { startHookServer, type HookServer } from "./hook-server.js";

export interface ClaudeCodeOptions {
  /** Override hook server bind port (0 = ephemeral for tests, -1 = disable HTTP listener). */
  hookPort?: number;
  /** Where the hook secret goes (default: ~/.deckpult/claude-hook.header). */
  secretFile?: string;
  approvals?: Omit<ApprovalOptions, "onChange">;
  readLimitsFile?: (path: string) => Promise<string>;
}

const DEFAULT_HOOK_PORT = 47832;

export const CLAUDE_CODE_MANIFEST: PluginManifest = {
  id: "claude-code",
  name: "Claude Code",
  version: "0.5.0",
  description: "Session status, Confirm / Cancel / Stop via PreToolUse hooks, and usage limits.",
  actions: [
    { id: "status", name: "Session status", description: "Live Claude Code session status tile", isWidget: true, params: [] },
    { id: "confirm", name: "Confirm tool", description: "Approve a waiting PreToolUse request", params: [] },
    { id: "cancel", name: "Cancel / Deny tool", description: "Deny a waiting PreToolUse request", params: [] },
    { id: "stop", name: "Stop session", description: "Deny the waiting request and end that session's turn", params: [] },
    { id: "limits", name: "Usage limits", description: "Live Claude usage limits (from AI Hub Bar if installed)", isWidget: true, params: [] },
  ],
  settings: [
    { key: "hookPort", label: "Local hook port", type: "number", defaultValue: 47832, placeholder: "47832" },
    { key: "aiHubBarPath", label: "AI Hub Bar status JSON (optional)", type: "text", placeholder: "~/.ai-hub-bar/status.json" },
  ],
};

export function createClaudeCodePlugin(opts: ClaudeCodeOptions = {}): DeckPultPlugin & {
  readonly boundPort: number | null;
  submitHookEvent(kind: string, body: Record<string, unknown>, aborted?: AbortSignal): Promise<object>;
} {
  let server: HookServer | null = null;
  let wantedPort = -1;
  let hookError = false;
  const statusTiles = new Map<string, KeyActionEvent>();
  const limitTiles = new Map<string, KeyActionEvent>();
  const confirmTiles = new Set<string>();
  let ctxRef: PluginContext | null = null;
  let limitsTimer: ReturnType<typeof setInterval> | undefined;
  const approvals = new Approvals({ ...opts.approvals, onChange: () => pushStatus() });

  const reader = opts.readLimitsFile ?? ((p: string) => readFile(p, "utf8"));

  function status(): { text: string; bgColor: number } {
    const request = approvals.current;
    if (request) {
      const count = approvals.waiting > 1 ? ` (1/${approvals.waiting})` : "";
      const project = request.project ? ` · ${request.project}` : "";
      // The count matters more than the end of a long name.
      return { text: `Approve ${request.toolName}${project}`.slice(0, 31 - count.length) + count, bgColor: 0xd97706 };
    }
    if (hookError) return { text: "Hook port error", bgColor: 0xdc2626 };
    switch (approvals.activity) {
      case "working":
        return { text: "Working…", bgColor: 0x2563eb };
      case "stopped":
        return { text: "Stopped", bgColor: 0xdc2626 };
      case "idle":
        return { text: "Idle", bgColor: 0 };
    }
  }

  function pushStatus() {
    if (!ctxRef) return;
    const { text, bgColor } = status();
    for (const tile of statusTiles.values()) {
      ctxRef.setTile({
        deviceId: tile.deviceId,
        pageId: tile.pageId,
        keyId: tile.keyId,
        valueText: text,
        // 0 is the deck's own tile colour. It has to be sent: a colour left out stays as it was.
        bgColor,
      });
    }
  }

  async function refreshLimits() {
    if (!ctxRef || limitTiles.size === 0) return;
    const rawPath = String(ctxRef.getSettings().aiHubBarPath ?? "").trim() || join(homedir(), ".ai-hub-bar", "status.json");
    const expanded = rawPath.startsWith("~/") ? join(homedir(), rawPath.slice(2)) : rawPath;
    try {
      const content = await reader(expanded);
      const parsed = JSON.parse(content) as { claude?: { usedPercent?: number; label?: string } };
      const pct = parsed?.claude?.usedPercent;
      if (typeof pct === "number" && Number.isFinite(pct)) {
        const clamped = Math.max(0, Math.min(100, Math.round(pct)));
        for (const tile of limitTiles.values()) {
          ctxRef.setTile({
            deviceId: tile.deviceId,
            pageId: tile.pageId,
            keyId: tile.keyId,
            valueText: parsed.claude?.label || `${clamped}%`,
            progress: clamped / 100,
          });
        }
      }
    } catch {
      // Optional integration (D-062): stay quiet if AI Hub Bar is not installed.
    }
  }

  /** The answer is Claude Code's hook output; `{}` means "no decision", and Claude asks in its own way. */
  async function submitHookEvent(kind: string, body: Record<string, unknown>, aborted?: AbortSignal): Promise<object> {
    const session = sessionId(body);
    if (kind === "pre-tool") {
      if (confirmTiles.size === 0) {
        // Nobody could press Confirm: waiting here would only hold Claude up and then deny.
        approvals.working(session);
        return {};
      }
      const { verdict, reason } = await approvals.ask(toolRequest(body), aborted);
      if (verdict === "none") return {};
      return {
        ...(verdict === "stop" ? { continue: false, stopReason: reason } : {}),
        hookSpecificOutput: {
          hookEventName: "PreToolUse",
          permissionDecision: verdict === "allow" ? "allow" : "deny",
          permissionDecisionReason: reason,
        },
      };
    }
    if (kind === "working" || kind === "post-tool") approvals.working(session);
    else if (kind === "stop") approvals.ended(session);
    else approvals.idle(session);
    return {};
  }

  function portFrom(settings: Record<string, unknown>): number {
    if (opts.hookPort !== undefined) return opts.hookPort;
    const port = Number(settings.hookPort);
    return Number.isInteger(port) && port > 0 && port < 65536 ? port : DEFAULT_HOOK_PORT;
  }

  async function listen(ctx: PluginContext, port: number): Promise<void> {
    if (port === wantedPort && server) return;
    wantedPort = port;
    const old = server;
    server = null;
    await old?.close();
    if (port < 0) return;
    try {
      server = await startHookServer(port, submitHookEvent, opts.secretFile);
      hookError = false;
    } catch (e) {
      hookError = true;
      ctx.log("error", `Claude Code hooks are off: ${e instanceof Error ? e.message : String(e)}`);
    }
    pushStatus();
  }

  return {
    manifest: CLAUDE_CODE_MANIFEST,
    get boundPort() {
      return server?.port ?? null;
    },
    submitHookEvent,

    async onStart(ctx) {
      ctxRef = ctx;
      limitsTimer = setInterval(() => void refreshLimits(), 30_000);
      await listen(ctx, portFrom(ctx.getSettings()));
    },

    async onSettingsChanged(ctx, settings) {
      await listen(ctx, portFrom(settings));
      await refreshLimits();
    },

    async onStop() {
      clearInterval(limitsTimer);
      approvals.clear("DeckPult was closed");
      await server?.close();
      server = null;
    },

    async onWillAppear(_ctx, ev) {
      const k = `${ev.deviceId}/${ev.pageId}/${ev.keyId}`;
      if (ev.actionId === "status") {
        statusTiles.set(k, ev);
        pushStatus();
      } else if (ev.actionId === "limits") {
        limitTiles.set(k, ev);
        await refreshLimits();
      } else if (ev.actionId === "confirm") {
        confirmTiles.add(k);
      }
    },

    onWillDisappear(_ctx, ev) {
      const k = `${ev.deviceId}/${ev.pageId}/${ev.keyId}`;
      statusTiles.delete(k);
      limitTiles.delete(k);
      confirmTiles.delete(k);
    },

    async onKeyDown(_ctx, ev) {
      if (ev.actionId === "confirm") {
        approvals.answer("allow", "Approved on DeckPult");
      } else if (ev.actionId === "cancel") {
        approvals.answer("deny", "Denied from DeckPult");
      } else if (ev.actionId === "stop") {
        approvals.answer("stop", "Stopped from DeckPult");
      } else if (ev.actionId === "limits") {
        await refreshLimits();
      }
    },
  };
}
