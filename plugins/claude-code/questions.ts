// Questions that wait on the screen of the computer (D-071, docs/CLAUDE-QUESTIONS.md), of two kinds:
// - The box Claude's desktop app shows at the end of a turn. Claude asks it with a tool call in the middle of the turn;
//   the box, and so the question here, appears when the turn has ended. The deck can answer it.
// - A question tool of Claude Code or Antigravity. It waits at once, and the deck can only show it and open the app.
import { basename } from "node:path";
import type { PluginQuestion } from "../../plugin-host/src/sdk.js";
import type { TextKey, Translate } from "../../plugin-host/src/text.js";
import { AGENTS, askedText, type Agent } from "./agents.js";

export const QUESTION_TOOL = "mcp__ccd_turn__wrap_up";

/** Buttons the app names itself: the tool call has no label for them. */
const APP_ACTIONS: Record<string, TextKey> = {
  commit: "plugin.claude-code.answer.commit",
  create_pr: "plugin.claude-code.answer.create_pr",
  merge: "plugin.claude-code.answer.merge",
  fix_ci: "plugin.claude-code.answer.fix_ci",
  address_comments: "plugin.claude-code.answer.address_comments",
  resolve_conflicts: "plugin.claude-code.answer.resolve_conflicts",
  verify: "plugin.claude-code.answer.verify",
  archive: "plugin.claude-code.answer.archive",
  new_session: "plugin.claude-code.answer.new_session",
};

const MAX_SESSIONS = 32;
/** A shown question whose hooks never say how it ended. */
export const SHOWN_FOR_MS = 10 * 60_000;

/** Tells the agents apart on the deck: the others are named, Claude's own stay as they were. */
export function sourceOf(agent: Agent, cwd: unknown): string {
  const project = typeof cwd === "string" ? basename(cwd) : "";
  if (agent === "claude") return project;
  return project ? `${AGENTS[agent]} · ${project}` : AGENTS[agent];
}

/** `open`: the question is on the computer's screen. `tool`: the asking tool of a shown question, until `until`. */
type Held = PluginQuestion & { open: boolean; tool?: string; until?: number };

function answers(actions: unknown, t: Translate): PluginQuestion["answers"] | undefined {
  let list = actions;
  if (typeof list === "string") {
    try {
      list = JSON.parse(list);
    } catch {
      return undefined;
    }
  }
  if (!Array.isArray(list) || list.length < 1 || list.length > 2) return undefined;
  const out: PluginQuestion["answers"] = [];
  for (const one of list as Array<{ action?: unknown; label?: unknown } | null>) {
    const action = typeof one?.action === "string" ? one.action : "";
    const label = typeof one?.label === "string" ? one.label.trim() : "";
    if (action) {
      if (!Object.hasOwn(APP_ACTIONS, action)) return undefined;
      out.push({ text: t(APP_ACTIONS[action]!), label: "", action });
    } else if (label) out.push({ text: label, label, action: "" });
    else return undefined;
  }
  return out;
}

export class Questions {
  /** By agent and session, oldest question first. */
  private readonly sessions = new Map<string, Held>();
  private nextId = 1;

  constructor(private readonly now: () => number = () => performance.now()) {}

  /** Those the user can see now. */
  get waiting(): PluginQuestion[] {
    const now = this.now();
    for (const [key, q] of this.sessions) if (q.until !== undefined && q.until <= now) this.sessions.delete(key);
    return [...this.sessions.values()].filter((q) => q.open).map(({ open: _open, tool: _tool, until: _until, ...question }) => question);
  }

  /** The wrap-up call of Claude's app. A call without a question (or with one we cannot answer) ends the one before. */
  asked(session: string, cwd: unknown, input: unknown, t: Translate): void {
    this.sessions.delete(`claude/${session}`);
    const fields = (input && typeof input === "object" ? input : {}) as Record<string, unknown>;
    const text = typeof fields.ask === "string" ? fields.ask.trim() : "";
    const found = answers(fields.actions, t);
    if (!session || !text || !found) return;
    this.keep("claude", session, cwd, text, found, { open: false });
  }

  /** A question tool runs: shown without answers, they are given in the agent itself. */
  shown(agent: Agent, session: string, cwd: unknown, tool: string, input: unknown): void {
    const text = askedText(input);
    if (!session || !text) return;
    this.sessions.delete(`${agent}/${session}`);
    this.keep(agent, session, cwd, text, [], { open: true, tool, until: this.now() + SHOWN_FOR_MS });
  }

  private keep(agent: Agent, session: string, cwd: unknown, text: string, found: PluginQuestion["answers"], state: Pick<Held, "open" | "tool" | "until">): void {
    this.sessions.set(`${agent}/${session}`, {
      id: `q${this.nextId++}`,
      agent,
      sessionId: session,
      project: sourceOf(agent, cwd),
      text,
      answers: found,
      ...state,
    });
    for (const old of this.sessions.keys()) if (this.sessions.size > MAX_SESSIONS) this.sessions.delete(old);
  }

  /** The turn is over: Claude's box is on the screen, and no question tool runs any more. */
  turnEnded(agent: Agent, session: string): void {
    const question = this.sessions.get(`${agent}/${session}`);
    if (question?.tool) this.sessions.delete(`${agent}/${session}`);
    else if (question) question.open = true;
  }

  /**
   * The session goes on (a prompt, also one that a button sent) or works again: its question is answered or old.
   * `ranTool`: a tool has run; a shown question ends only with its own tool, not with one that ran beside it.
   */
  goesOn(agent: Agent, session: string, ranTool?: string): void {
    const question = this.sessions.get(`${agent}/${session}`);
    if (!question?.open || (question.tool && ranTool !== undefined && ranTool !== question.tool)) return;
    this.sessions.delete(`${agent}/${session}`);
  }

  gone(agent: Agent, session: string): void {
    this.sessions.delete(`${agent}/${session}`);
  }

  clear(): void {
    this.sessions.clear();
  }
}
