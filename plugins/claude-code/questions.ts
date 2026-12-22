// The question Claude's desktop app shows at the end of a turn (D-071, docs/CLAUDE-QUESTIONS.md). Claude asks it with a
// tool call in the middle of the turn; the box, and so the question here, appears when the turn has ended.
import { basename } from "node:path";
import type { PluginQuestion } from "../../plugin-host/src/sdk.js";
import type { TextKey, Translate } from "../../plugin-host/src/text.js";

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
  /** By session, oldest question first. `open`: the turn has ended, the question is on Claude's screen. */
  private readonly sessions = new Map<string, PluginQuestion & { open: boolean }>();
  private nextId = 1;

  /** Those the user can answer now. */
  get waiting(): PluginQuestion[] {
    return [...this.sessions.values()].filter((q) => q.open).map(({ open: _open, ...question }) => question);
  }

  /** The call that asks. A call without a question (or with one we cannot answer) ends the one before. */
  asked(session: string, cwd: unknown, input: unknown, t: Translate): void {
    this.sessions.delete(session);
    const fields = (input && typeof input === "object" ? input : {}) as Record<string, unknown>;
    const text = typeof fields.ask === "string" ? fields.ask.trim() : "";
    const found = answers(fields.actions, t);
    if (!session || !text || !found) return;
    this.sessions.set(session, {
      id: `q${this.nextId++}`,
      sessionId: session,
      project: typeof cwd === "string" ? basename(cwd) : "",
      text,
      answers: found,
      open: false,
    });
    for (const old of this.sessions.keys()) if (this.sessions.size > MAX_SESSIONS) this.sessions.delete(old);
  }

  /** The turn is over: the box is on the screen. */
  turnEnded(session: string): void {
    const question = this.sessions.get(session);
    if (question) question.open = true;
  }

  /** The session goes on (a prompt, also one that a button sent) or works again: its open question is answered or old. */
  goesOn(session: string): void {
    if (this.sessions.get(session)?.open) this.sessions.delete(session);
  }

  gone(session: string): void {
    this.sessions.delete(session);
  }

  clear(): void {
    this.sessions.clear();
  }
}
