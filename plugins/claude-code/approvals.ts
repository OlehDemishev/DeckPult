// Tool requests waiting for a key on the deck, and what each Claude Code session is doing. Several sessions (and
// parallel tool calls of one session) wait side by side: the deck shows the oldest, and a key answers that one only.
import { basename } from "node:path";

export type Verdict = "allow" | "deny" | "stop" | "none";

export interface ToolRequest {
  sessionId: string;
  toolName: string;
  /** Folder name of the session's project, to tell sessions apart on the deck. */
  project: string;
}

interface Waiting extends ToolRequest {
  settle: (verdict: Verdict, reason: string) => void;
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
    toolName: typeof body.tool_name === "string" && body.tool_name ? body.tool_name : "tool",
    project: typeof body.cwd === "string" ? basename(body.cwd) : "",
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
  private readonly now: () => number;

  constructor(private readonly opts: ApprovalOptions) {
    this.now = opts.now ?? (() => performance.now());
  }

  get current(): ToolRequest | undefined {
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
  ask(request: ToolRequest, aborted?: AbortSignal): Promise<{ verdict: Verdict; reason: string }> {
    return new Promise((resolve) => {
      const entry: Waiting = {
        ...request,
        settle: (verdict, reason) => {
          const index = this.queue.indexOf(entry);
          if (index < 0) return;
          clearTimeout(timer);
          this.queue.splice(index, 1);
          if (index === 0) this.shownAt = this.now();
          if (verdict === "allow") this.mark(entry.sessionId, "working");
          else if (verdict === "stop") this.mark(entry.sessionId, "stopped");
          else if (verdict === "none") this.sessions.delete(entry.sessionId);
          resolve({ verdict, reason });
          this.opts.onChange();
        },
      };
      const timer = setTimeout(() => entry.settle("deny", "DeckPult approval timed out"), this.opts.timeoutMs ?? 120_000);
      this.queue.push(entry);
      if (this.queue.length === 1) this.shownAt = this.now();
      aborted?.addEventListener("abort", () => entry.settle("none", "The hook went away"), { once: true });
      if (aborted?.aborted) entry.settle("none", "The hook went away");
      else this.opts.onChange();
    });
  }

  /** Answers the request on the deck's screen. False if there was none, or it only just came up. */
  answer(verdict: "allow" | "deny" | "stop", reason: string): boolean {
    const head = this.queue[0];
    if (!head) return false;
    if (verdict === "allow" && this.now() - this.shownAt < (this.opts.settleMs ?? 400)) return false;
    head.settle(verdict, reason);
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

  /** The session finished its turn: only its own requests go. */
  ended(session: string): void {
    for (const entry of this.queue.filter((e) => e.sessionId === session)) entry.settle("deny", "Session stopped");
    if (this.sessions.get(session)?.state !== "stopped") this.sessions.delete(session);
    this.opts.onChange();
  }

  clear(reason: string): void {
    for (const entry of [...this.queue]) entry.settle("deny", reason);
    this.sessions.clear();
  }

  private mark(session: string, state: "working" | "stopped"): void {
    for (const [id, s] of this.sessions) if (this.now() - s.at >= FORGET_SESSION_MS) this.sessions.delete(id);
    this.sessions.set(session, { state, at: this.now() });
  }
}
