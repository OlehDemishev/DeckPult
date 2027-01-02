// Claude Code plugin (D-062): local hook server for PermissionRequest Confirm/Cancel/Stop (D-069) + session status + AI Hub Bar limits.
// Codex and Antigravity reach the same server; `agents.ts` holds what differs between them.
import { readFile } from "node:fs/promises";
import { homedir } from "node:os";
import { join } from "node:path";
import type {
  DeckPultPlugin,
  KeyActionEvent,
  PluginContext,
  PluginManifest,
  PluginRequest,
} from "../../plugin-host/src/sdk.js";
import { fitValue } from "../../plugin-host/src/text.js";
import { ASKING_TOOLS, hookBody, permissionOutput, type Agent } from "./agents.js";
import { Approvals, sessionId, toolRequest, type ApprovalOptions } from "./approvals.js";
import { QUESTION_TOOL, Questions, SHOWN_FOR_MS, sourceOf } from "./questions.js";
import { DEFAULT_HOOK_PORT, startHookServer, type HookServer } from "./hook-server.js";

export interface ClaudeCodeOptions {
  /** Override hook server bind port (0 = ephemeral for tests, -1 = disable HTTP listener). */
  hookPort?: number;
  /** Where the hook secret goes, or a name for the bound port (default: `defaultSecretFile(port)` in ~/.deckpult). */
  secretFile?: string | ((boundPort: number) => string);
  approvals?: Omit<ApprovalOptions, "onChange">;
  readLimitsFile?: (path: string) => Promise<string>;
}

export const CLAUDE_CODE_MANIFEST: PluginManifest = {
  id: "claude-code",
  name: "plugin.claude-code.name",
  version: "0.7.0",
  description: "plugin.claude-code.desc",
  actions: [
    { id: "status", name: "plugin.claude-code.action.status.name", description: "plugin.claude-code.action.status.desc", isWidget: true, params: [] },
    { id: "confirm", name: "plugin.claude-code.action.confirm.name", description: "plugin.claude-code.action.confirm.desc", params: [] },
    { id: "cancel", name: "plugin.claude-code.action.cancel.name", description: "plugin.claude-code.action.cancel.desc", params: [] },
    { id: "stop", name: "plugin.claude-code.action.stop.name", description: "plugin.claude-code.action.stop.desc", params: [] },
    { id: "limits", name: "plugin.claude-code.action.limits.name", description: "plugin.claude-code.action.limits.desc", isWidget: true, params: [] },
  ],
  settings: [
    { key: "hookPort", label: "plugin.claude-code.setting.hookPort.label", type: "number", defaultValue: 47832 },
    { key: "aiHubBarPath", label: "plugin.claude-code.setting.aiHubBarPath.label", type: "text", placeholder: "plugin.claude-code.setting.aiHubBarPath.placeholder" },
  ],
};

/** Claude's questions and plans need a choice or a text, not a yes. */
const OWN_QUESTIONS = new Set([...ASKING_TOOLS, "ExitPlanMode"]);

export function createClaudeCodePlugin(opts: ClaudeCodeOptions = {}): DeckPultPlugin & {
  readonly boundPort: number | null;
  submitHookEvent(kind: string, body: Record<string, unknown>, aborted?: AbortSignal, agent?: Agent): Promise<object>;
} {
  let server: HookServer | null = null;
  let wantedPort = -1;
  let hookError = false;
  const statusTiles = new Map<string, KeyActionEvent>();
  const limitTiles = new Map<string, KeyActionEvent>();
  const confirmTiles = new Map<string, KeyActionEvent>();
  let ctxRef: PluginContext | null = null;
  let limitsTimer: ReturnType<typeof setInterval> | undefined;
  const approvals = new Approvals({ ...opts.approvals, onChange: () => pushStatus() });
  const now = opts.approvals?.now ?? (() => performance.now());
  const questions = new Questions(opts.approvals?.now);
  let expiry: ReturnType<typeof setTimeout> | undefined;
  let shownRequest = "null";
  let shownQuestions = "[]";
  /** Decks that show their Confirm page because a request waits. */
  const held = new Map<string, string>();

  const reader = opts.readLimitsFile ?? ((p: string) => readFile(p, "utf8"));

  function status(ctx: PluginContext): { text: string; bgColor: number } {
    const { t } = ctx;
    const request = approvals.current;
    if (request) {
      const count = approvals.waiting > 1 ? ` (1/${approvals.waiting})` : "";
      const project = request.project ? ` · ${request.project}` : "";
      const tool = request.toolName || t("plugin.claude-code.tile.unknown_tool");
      // The count matters more than the end of a long name.
      return { text: fitValue(t("plugin.claude-code.tile.approve", { tool }) + project, count), bgColor: 0xd97706 };
    }
    if (hookError) return { text: t("plugin.claude-code.tile.port_error"), bgColor: 0xdc2626 };
    const [question, ...others] = ctx.hostHas("questions") ? questions.waiting : [];
    if (question) {
      const project = question.project ? ` · ${question.project}` : "";
      const count = others.length > 0 ? ` (${others.length + 1})` : "";
      return { text: fitValue(ctx.t("plugin.claude-code.tile.question") + project, count), bgColor: 0xd97706 };
    }
    switch (approvals.activity) {
      case "working":
        return { text: t("plugin.claude-code.tile.working"), bgColor: 0x2563eb };
      case "stopped":
        return { text: t("plugin.claude-code.tile.stopped"), bgColor: 0xdc2626 };
      case "idle":
        return { text: t("plugin.claude-code.tile.idle"), bgColor: 0 };
    }
  }

  /** The request the deck shows, for the app's menu bar panel. */
  function pushRequest(ctx: PluginContext) {
    const head = approvals.current;
    const request: PluginRequest | null = head
      ? {
          id: head.id,
          title: ctx.t("plugin.claude-code.tile.approve", { tool: head.toolName || ctx.t("plugin.claude-code.tile.unknown_tool") }),
          source: head.project,
          detail: head.detail,
          position: 1,
          count: approvals.waiting,
          expiresInMs: Math.max(0, Math.round(head.expiresAt - now())),
        }
      : null;
    // The time left changes on every call: only a change of what is asked is news.
    const key = JSON.stringify(request && { ...request, expiresInMs: 0 });
    if (key === shownRequest) return;
    shownRequest = key;
    ctx.showRequest(request);
  }

  /** A request to run a tool goes first: until it is answered, the decks show no question. */
  function pushQuestions(ctx: PluginContext) {
    if (!ctx.hostHas("questions")) return;
    const list = approvals.current ? [] : questions.waiting;
    const key = JSON.stringify(list);
    // A shown question goes by itself when its hooks never end it.
    clearTimeout(expiry);
    if (list.some((q) => q.answers.length === 0)) expiry = setTimeout(() => pushStatus(), SHOWN_FOR_MS + 100);
    expiry?.unref?.();
    if (key === shownQuestions) return;
    shownQuestions = key;
    ctx.showQuestions(list);
  }

  /** While a request waits, every deck shows the page with its (first) Confirm tile; nobody would see it on another page. */
  function holdPages(ctx: PluginContext) {
    const wanted = new Map<string, string>();
    if (approvals.current) {
      for (const { deviceId, pageId } of confirmTiles.values()) if (!wanted.has(deviceId)) wanted.set(deviceId, pageId);
    }
    for (const deviceId of new Set([...held.keys(), ...wanted.keys()])) {
      const pageId = wanted.get(deviceId) ?? null;
      if (pageId === (held.get(deviceId) ?? null)) continue;
      if (pageId === null) held.delete(deviceId);
      else held.set(deviceId, pageId);
      ctx.holdPage(deviceId, pageId);
    }
  }

  function pushStatus() {
    if (!ctxRef) return;
    pushRequest(ctxRef);
    holdPages(ctxRef);
    pushQuestions(ctxRef);
    const { text, bgColor } = status(ctxRef);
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
  async function submitHookEvent(
    kind: string,
    raw: Record<string, unknown>,
    aborted?: AbortSignal,
    agent: Agent = "claude",
  ): Promise<object> {
    const body = hookBody(agent, raw);
    const session = sessionId(body);
    const tool = typeof body.tool_name === "string" ? body.tool_name : "";
    if (kind === "pre-tool") {
      // Only Antigravity: its question tool. `{}` leaves the call to the agent's own rules.
      if (ASKING_TOOLS.has(tool)) {
        approvals.working(session);
        questions.shown(agent, session, body.cwd, tool, body.tool_input);
        pushStatus();
      }
      return {};
    }
    if (kind === "permission") {
      if (ASKING_TOOLS.has(tool)) questions.shown(agent, session, body.cwd, tool, body.tool_input);
      if (confirmTiles.size === 0 || OWN_QUESTIONS.has(tool)) {
        // Nobody could press Confirm, or a yes alone would be no answer: the question stays in Claude only.
        approvals.working(session);
        return {};
      }
      // The agent's name tells the requests apart.
      const answer = await approvals.ask({ ...toolRequest(body), project: sourceOf(agent, body.cwd) }, aborted);
      if (answer.verdict === "none" || !ctxRef) return {};
      return permissionOutput(agent, answer.verdict, ctxRef.t(answer.reason));
    }
    if (kind === "post-tool") {
      if (agent === "claude" && tool === QUESTION_TOOL && ctxRef) questions.asked(session, body.cwd, body.tool_input, ctxRef.t);
      else questions.goesOn(agent, session, tool);
      approvals.ran({ ...toolRequest(body), project: sourceOf(agent, body.cwd) });
    } else if (kind === "prompt") {
      questions.goesOn(agent, session);
      approvals.prompted(session);
    } else if (kind === "stop") {
      // The end of a session posts here too.
      if (body.hook_event_name === "SessionEnd" || body.hook_event_name === "Interrupt") questions.gone(agent, session);
      else questions.turnEnded(agent, session);
      approvals.ended(session);
    }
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
      clearTimeout(expiry);
      questions.clear();
      approvals.clear();
      if (ctxRef) {
        pushRequest(ctxRef);
        pushQuestions(ctxRef);
      }
      await server?.close();
      server = null;
    },

    async onWillAppear(ctx, ev) {
      const k = `${ev.deviceId}/${ev.pageId}/${ev.keyId}`;
      if (ev.actionId === "status") {
        statusTiles.set(k, ev);
        pushStatus();
      } else if (ev.actionId === "limits") {
        limitTiles.set(k, ev);
        await refreshLimits();
      } else if (ev.actionId === "confirm") {
        confirmTiles.set(k, ev);
        holdPages(ctx);
      }
    },

    onWillDisappear(ctx, ev) {
      const k = `${ev.deviceId}/${ev.pageId}/${ev.keyId}`;
      statusTiles.delete(k);
      limitTiles.delete(k);
      confirmTiles.delete(k);
      holdPages(ctx);
    },

    onRequestAnswer(_ctx, ev) {
      if (ev.verdict === "allow") approvals.answer("allow", "plugin.claude-code.reason.approved", ev.requestId);
      else approvals.answer("deny", "plugin.claude-code.reason.denied", ev.requestId);
    },

    async onKeyDown(ctx, ev) {
      if (ev.actionId === "confirm") {
        approvals.answer("allow", "plugin.claude-code.reason.approved");
      } else if (ev.actionId === "cancel") {
        approvals.answer("deny", "plugin.claude-code.reason.denied");
      } else if (ev.actionId === "stop") {
        approvals.answer("stop", "plugin.claude-code.reason.stopped");
      } else if (ev.actionId === "limits") {
        await refreshLimits();
      } else if (ev.actionId === "status" && ctx.hostHas("questions") && questions.waiting.length > 0 && !approvals.current) {
        ctx.openQuestion(ev.deviceId);
      }
    },
  };
}
