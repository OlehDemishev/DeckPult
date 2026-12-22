// Tool requests waiting for a key on the deck, and what each Claude Code session is doing. Several sessions (and
// parallel tool calls of one session) wait side by side: the deck shows the oldest, and a key answers that one only.
import { basename } from "node:path";
import type { TextKey } from "../../plugin-host/src/text.js";

/** `none`: no answer from here; the question stays open in Claude. A reason goes back to Claude Code, which shows it. */
export type Answer = { verdict: "allow" | "deny" | "stop"; reason: TextKey } | { verdict: "none" };

export interface ToolRequest {
  sessionId: string;
  /** Empty when the hook did not name one. */
  toolName: string;
  /** Folder name of the session's project, to tell sessions apart on the deck. */
  project: string;
  /** The command, file or address the tool is about; empty if none. */
  detail: string;
  /** The whole tool input, to recognise the call when it has run. */
  input: string;
}

export interface WaitingRequest extends ToolRequest {
  /** Names the request when the app answers it. */
  id: string;
  /** In `now()` time. */
  expiresAt: number;
}

interface Waiting extends WaitingRequest {
  settle: (answer: Answer) => void;
}

const DETAIL_CHARS = 500;

/** The same input always gives the same text, whatever the order of its fields. */
function canonical(value: unknown): string {
  return JSON.stringify(value ?? null, (_key, v: unknown) =>
    v && typeof v === "object" && !Array.isArray(v) ? Object.fromEntries(Object.entries(v).sort(([a], [b]) => (a < b ? -1 : 1))) : v,
  );
}

/** What the tool works on, as Claude Code names it in `tool_input`. */
function detailOf(input: unknown): string {
  if (!input || typeof input !== "object") return "";
  const fields = input as Record<string, unknown>;
  for (const key of ["command", "file_path", "notebook_path", "url", "pattern", "query", "description"]) {
    const value = fields[key];
    if (typeof value === "string" && value.trim()) return value.trim().slice(0, DETAIL_CHARS);
  }
  return "";
}

export interface ApprovalOptions {
  timeoutMs?: number;
  /** Confirm is ignored this long after a request came up: the finger was meant for the one before. */
  settleMs?: number;
  now?: () => number;
  onChange: () => void;
}

export function toolRequest(body: Record<string, unknown>): ToolRequest {
  return {
    sessionId: sessionId(body),
    toolName: typeof body.tool_name === "string" ? body.tool_name : "",
    project: typeof body.cwd === "string" ? basename(body.cwd) : "",
    detail: detailOf(body.tool_input),
    input: canonical(body.tool_input),
  };
}

export function sessionId(body: Record<string, unknown>): string {
  return typeof body.session_id === "string" ? body.session_id.slice(0, 128) : "";
}

const FORGET_SESSION_MS = 30 * 60_000;

export class Approvals {
  private readonly queue: Waiting[] = [];
  private readonly sessions = new Map<string, { state: "working" | "stopped"; at: number }>();
  private shownAt = -Infinity;
  private nextId = 1;
  private readonly now: () => number;

  constructor(private readonly opts: ApprovalOptions) {
    this.now = opts.now ?? (() => performance.now());
  }

  get current(): WaitingRequest | undefined {
    return this.queue[0];
  }

  get waiting(): number {
    return this.queue.length;
  }

  /** What to show while nothing waits. */
  get activity(): "working" | "stopped" | "idle" {
    const states = [...this.sessions.values()].filter((s) => this.now() - s.at < FORGET_SESSION_MS).map((s) => s.state);
    return states.includes("working") ? "working" : states.includes("stopped") ? "stopped" : "idle";
  }

  /** Resolves when a key answers this request, it times out, its session ends or the hook goes away. */
  ask(request: ToolRequest, aborted?: AbortSignal): Promise<Answer> {
    return new Promise((resolve) => {
      const timeoutMs = this.opts.timeoutMs ?? 120_000;
      const entry: Waiting = {
        ...request,
        id: String(this.nextId++),
        expiresAt: this.now() + timeoutMs,
        settle: (answer) => {
          const index = this.queue.indexOf(entry);
          if (index < 0) return;
          clearTimeout(timer);
          this.queue.splice(index, 1);
          if (index === 0) this.shownAt = this.now();
          if (answer.verdict === "allow") this.mark(entry.sessionId, "working");
          else if (answer.verdict === "stop") this.mark(entry.sessionId, "stopped");
          else if (answer.verdict === "none") this.sessions.delete(entry.sessionId);
          resolve(answer);
          this.opts.onChange();
        },
      };
      const timer = setTimeout(() => entry.settle({ verdict: "none" }), timeoutMs);
      this.queue.push(entry);
      if (this.queue.length === 1) this.shownAt = this.now();
      aborted?.addEventListener("abort", () => entry.settle({ verdict: "none" }), { once: true });
      if (aborted?.aborted) entry.settle({ verdict: "none" });
      else this.opts.onChange();
    });
  }

  /**
   * Answers the request on the deck's screen. False if there was none, it only just came up, or `id` names another one
   * (the app showed a request that has gone meanwhile).
   */
  answer(verdict: "allow" | "deny" | "stop", reason: TextKey, id?: string): boolean {
    const head = this.queue[0];
    if (!head || (id !== undefined && head.id !== id)) return false;
    if (verdict === "allow" && this.now() - this.shownAt < (this.opts.settleMs ?? 1000)) return false;
    head.settle({ verdict, reason });
    return true;
  }

  working(session: string): void {
    this.mark(session, "working");
    this.opts.onChange();
  }

  idle(session: string): void {
    this.sessions.delete(session);
    this.opts.onChange();
  }

  /**
   * A tool has run. If its request still waits here, it was answered in Claude, which does not tell the hook: take one
   * such request off the deck. Others of the session (parallel calls, subagents) still wait.
   */
  ran(tool: ToolRequest): void {
    const same = (e: Waiting) => e.sessionId === tool.sessionId && e.toolName === tool.toolName && e.input === tool.input;
    this.queue.find(same)?.settle({ verdict: "none" });
    this.working(tool.sessionId);
  }

  /** A new prompt: whatever the session asked before has been answered or given up. */
  prompted(session: string): void {
    this.withdraw(session);
    this.working(session);
  }

  /** The session finished its turn: only its own requests go. */
  ended(session: string): void {
    this.withdraw(session);
    if (this.sessions.get(session)?.state !== "stopped") this.sessions.delete(session);
    this.opts.onChange();
  }

  clear(): void {
    for (const entry of [...this.queue]) entry.settle({ verdict: "none" });
    this.sessions.clear();
  }

  private withdraw(session: string): void {
    for (const entry of this.queue.filter((e) => e.sessionId === session)) entry.settle({ verdict: "none" });
  }

  private mark(session: string, state: "working" | "stopped"): void {
    for (const [id, s] of this.sessions) if (this.now() - s.at >= FORGET_SESSION_MS) this.sessions.delete(id);
    this.sessions.set(session, { state, at: this.now() });
  }
}
