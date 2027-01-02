// The agents whose hooks reach the plugin. Each one is turned into the shape of Claude Code's hooks here, and gets its
// answer back in its own shape; everything between is the same for all (docs/CLAUDE-QUESTIONS.md, "Other agents").

export const AGENTS = { claude: "Claude", codex: "Codex", antigravity: "Antigravity" } as const;
export type Agent = keyof typeof AGENTS;

/** Tools with which an agent asks the user something that a yes cannot answer. */
export const ASKING_TOOLS: ReadonlySet<string> = new Set(["AskUserQuestion", "ask_question"]);

type Body = Record<string, unknown>;

const record = (value: unknown): Body => (value && typeof value === "object" && !Array.isArray(value) ? (value as Body) : {});

/** Antigravity names its fields in camelCase and the tool in `toolCall`; Codex names them like Claude Code. */
export function hookBody(agent: Agent, body: Body): Body {
  if (agent !== "antigravity") return body;
  const call = record(body.toolCall);
  const folders = Array.isArray(body.workspacePaths) ? body.workspacePaths : [];
  return {
    session_id: body.conversationId,
    hook_event_name: body.hookEventName,
    cwd: typeof folders[0] === "string" ? folders[0] : body.cwd,
    tool_name: call.name,
    tool_input: call.args,
  };
}

/** The first question a tool call asks: `questions[0].question` (Claude Code and Antigravity alike). */
export function askedText(input: unknown): string {
  const { questions } = record(input);
  const text = record(Array.isArray(questions) ? questions[0] : undefined).question;
  return typeof text === "string" ? text.trim() : "";
}

/** The answer to a permission request. Codex fails a hook closed on `interrupt`, so "stop" is a plain no there. */
export function permissionOutput(agent: Agent, verdict: "allow" | "deny" | "stop", message: string): object {
  const decision =
    verdict === "allow"
      ? { behavior: "allow" }
      : { behavior: "deny", message, ...(verdict === "stop" && agent === "claude" ? { interrupt: true } : {}) };
  return { hookSpecificOutput: { hookEventName: "PermissionRequest", decision } };
}
