// Claude Code plugin (D-062): local hook server for PreToolUse Confirm/Cancel/Stop + session status + AI Hub Bar limits.
import { createServer, type IncomingMessage, type Server, type ServerResponse } from "node:http";
import { readFile } from "node:fs/promises";
import { homedir } from "node:os";
import { join } from "node:path";
import type { DeckPultPlugin, KeyActionEvent, PluginContext, PluginManifest } from "../../plugin-host/src/sdk.js";

export interface PendingApproval {
  toolName: string;
  resolve: (decision: { decision: "approve" | "block"; reason?: string }) => void;
  timer: ReturnType<typeof setTimeout>;
}

export interface ClaudeCodeOptions {
  /** Override hook server bind port (0 = ephemeral for tests, -1 = disable HTTP listener). */
  hookPort?: number;
  readLimitsFile?: (path: string) => Promise<string>;
}

export const CLAUDE_CODE_MANIFEST: PluginManifest = {
  id: "claude-code",
  name: "Claude Code",
  version: "0.5.0",
  description: "Session status, Confirm / Cancel / Stop via PreToolUse hooks, and usage limits.",
  actions: [
    { id: "status", name: "Session status", description: "Live Claude Code session status tile", isWidget: true, params: [] },
    { id: "confirm", name: "Confirm tool", description: "Approve a waiting PreToolUse request", params: [] },
    { id: "cancel", name: "Cancel / Deny tool", description: "Deny a waiting PreToolUse request", params: [] },
    { id: "stop", name: "Stop session", description: "Deny and signal stop to the active session", params: [] },
    { id: "limits", name: "Usage limits", description: "Live Claude usage limits (from AI Hub Bar if installed)", isWidget: true, params: [] },
  ],
  settings: [
    { key: "hookPort", label: "Local hook port", type: "number", defaultValue: 47832, placeholder: "47832" },
    { key: "aiHubBarPath", label: "AI Hub Bar status JSON (optional)", type: "text", placeholder: "~/.ai-hub-bar/status.json" },
  ],
};

export function createClaudeCodePlugin(opts: ClaudeCodeOptions = {}): DeckPultPlugin & {
  readonly boundPort: number | null;
  submitHookEvent(kind: string, body: Record<string, unknown>): Promise<{ decision?: "approve" | "block"; reason?: string }>;
  resolvePending(decision: "approve" | "block", reason?: string): boolean;
} {
  let server: Server | null = null;
  let boundPort: number | null = null;
  let state: { status: "idle" | "working" | "waiting" | "stopped"; tool: string } = { status: "idle", tool: "" };
  let pending: PendingApproval | null = null;
  const statusTiles = new Map<string, KeyActionEvent>();
  const limitTiles = new Map<string, KeyActionEvent>();
  let ctxRef: PluginContext | null = null;
  let limitsTimer: ReturnType<typeof setInterval> | undefined;

  const reader = opts.readLimitsFile ?? ((p: string) => readFile(p, "utf8"));

  function pushStatus() {
    if (!ctxRef) return;
    const text =
      state.status === "waiting"
        ? `Approve ${state.tool || "tool"}`.slice(0, 31)
        : state.status === "working"
          ? "Working…"
          : state.status === "stopped"
            ? "Stopped"
            : "Idle";
    const bgColor =
      state.status === "waiting" ? 0xd97706 : state.status === "working" ? 0x2563eb : state.status === "stopped" ? 0xdc2626 : 0;
    for (const tile of statusTiles.values()) {
      ctxRef.setTile({
        deviceId: tile.deviceId,
        pageId: tile.pageId,
        keyId: tile.keyId,
        valueText: text,
        ...(bgColor ? { bgColor } : {}),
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

  function resolvePending(decision: "approve" | "block", reason?: string): boolean {
    if (!pending) return false;
    const cur = pending;
    pending = null;
    clearTimeout(cur.timer);
    state = decision === "approve" ? { status: "working", tool: "" } : { status: reason?.includes("Stopped") ? "stopped" : "idle", tool: "" };
    pushStatus();
    cur.resolve(reason ? { decision, reason } : { decision });
    return true;
  }

  function submitHookEvent(kind: string, body: Record<string, unknown>): Promise<{ decision?: "approve" | "block"; reason?: string }> {
    if (kind === "pre-tool") {
      // Replace any older stuck approval cleanly.
      if (pending) resolvePending("block", "Superseded by newer tool request");
      const toolName = String(body.tool_name ?? body.toolName ?? "tool");
      state = { status: "waiting", tool: toolName };
      pushStatus();
      return new Promise((resolve) => {
        const timer = setTimeout(() => {
          if (pending?.resolve === resolve) {
            pending = null;
            state = { status: "idle", tool: "" };
            pushStatus();
            resolve({ decision: "block", reason: "DeckPult approval timed out" });
          }
        }, 120_000);
        pending = { toolName, resolve, timer };
      });
    }
    if (kind === "stop") {
      resolvePending("block", "Session stopped");
      state = { status: "idle", tool: "" };
      pushStatus();
    } else if (kind === "working" || kind === "post-tool") {
      state = { status: "working", tool: "" };
      pushStatus();
    } else if (kind === "idle" || kind === "notification") {
      state = { status: "idle", tool: "" };
      pushStatus();
    }
    return Promise.resolve({});
  }

  async function handleHttp(req: IncomingMessage, res: ServerResponse) {
    if (req.method !== "POST" || !req.url?.startsWith("/hook/")) {
      res.writeHead(404).end();
      return;
    }
    const kind = req.url.slice("/hook/".length).split("?")[0] ?? "";
    const chunks: Buffer[] = [];
    for await (const c of req) chunks.push(Buffer.isBuffer(c) ? c : Buffer.from(c));
    let body: Record<string, unknown> = {};
    try {
      body = chunks.length ? (JSON.parse(Buffer.concat(chunks).toString("utf8")) as Record<string, unknown>) : {};
    } catch {
      res.writeHead(400).end();
      return;
    }
    const answer = await submitHookEvent(kind, body);
    res.writeHead(200, { "content-type": "application/json" }).end(JSON.stringify(answer));
  }

  return {
    manifest: CLAUDE_CODE_MANIFEST,
    get boundPort() {
      return boundPort;
    },
    submitHookEvent,
    resolvePending,

    async onStart(ctx) {
      ctxRef = ctx;
      const desiredPort = opts.hookPort ?? Number(ctx.getSettings().hookPort ?? 47832);
      if (desiredPort >= 0) {
        server = createServer((req, res) => void handleHttp(req, res));
        await new Promise<void>((resolve) => {
          server!.once("error", () => {
            server = null;
            boundPort = null;
            resolve();
          });
          server!.listen(desiredPort, "127.0.0.1", () => {
            const addr = server?.address();
            boundPort = addr && typeof addr === "object" ? addr.port : desiredPort;
            resolve();
          });
        });
      }
      limitsTimer = setInterval(() => void refreshLimits(), 30_000);
    },

    async onStop() {
      clearInterval(limitsTimer);
      resolvePending("block", "Plugin stopped");
      if (server) {
        await new Promise<void>((r) => server!.close(() => r()));
        server = null;
        boundPort = null;
      }
    },

    async onWillAppear(_ctx, ev) {
      const k = `${ev.deviceId}/${ev.pageId}/${ev.keyId}`;
      if (ev.actionId === "status") {
        statusTiles.set(k, ev);
        pushStatus();
      } else if (ev.actionId === "limits") {
        limitTiles.set(k, ev);
        await refreshLimits();
      }
    },

    onWillDisappear(_ctx, ev) {
      const k = `${ev.deviceId}/${ev.pageId}/${ev.keyId}`;
      statusTiles.delete(k);
      limitTiles.delete(k);
    },

    async onKeyDown(_ctx, ev) {
      if (ev.actionId === "confirm") {
        resolvePending("approve");
      } else if (ev.actionId === "cancel") {
        resolvePending("block", "Denied from DeckPult");
      } else if (ev.actionId === "stop") {
        resolvePending("block", "Stopped from DeckPult");
        state = { status: "stopped", tool: "" };
        pushStatus();
      } else if (ev.actionId === "limits") {
        await refreshLimits();
      }
    },
  };
}
