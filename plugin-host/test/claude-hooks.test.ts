// The hook endpoint of the Claude Code plugin over real HTTP: who may talk to it, and who gets which answer.
import { mkdtemp, readFile, rm, stat } from "node:fs/promises";
import { createServer, request, type OutgoingHttpHeaders } from "node:http";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { execFile } from "node:child_process";
import { promisify } from "node:util";
import { afterEach, beforeEach, expect, test } from "vitest";
import { createClaudeCodePlugin, type ClaudeCodeOptions } from "../../plugins/claude-code/index.js";
import { DEFAULT_HOOK_PORT, MAX_HOOK_BODY, defaultSecretFile, secretFileName } from "../../plugins/claude-code/hook-server.js";
import { claudeHookCommand, hookSecretFileName } from "../../editor/src/lib/host/claude-hook.js";
import { PluginRuntime } from "../src/host.js";
import type { PluginToHostMessage } from "../src/sdk.js";

let folder: string;
let secretFile: string;
let cleanup: Array<() => Promise<unknown>> = [];
beforeEach(async () => {
  folder = await mkdtemp(join(tmpdir(), "deckpult-hooks-"));
  secretFile = join(folder, "sub", "claude-hook.header");
});
afterEach(async () => {
  for (const c of cleanup) await c();
  cleanup = [];
  await rm(folder, { recursive: true, force: true });
});

async function start(opts: ClaudeCodeOptions = {}, confirmTile = true) {
  const sent: PluginToHostMessage[] = [];
  const logs: string[] = [];
  const runtime = new PluginRuntime((m) => sent.push(m), (_id, level, msg) => logs.push(`${level}: ${msg}`));
  const claude = createClaudeCodePlugin({ hookPort: 0, secretFile, approvals: { settleMs: 0 }, ...opts });
  runtime.register(claude);
  cleanup.push(() => runtime.stopAll());
  await runtime.handleMessage({ event: "registered", devices: [], settings: {} });
  const tile = (actionId: string) => ({ deviceId: "dp-1", pageId: "ai", keyId: actionId, pluginId: "claude-code", actionId, params: {} });
  await runtime.handleMessage({ event: "willAppear", ...tile("status") });
  if (confirmTile) await runtime.handleMessage({ event: "willAppear", ...tile("confirm") });
  const shown = () => {
    const last = sent.filter((m) => m.event === "setTile" && m.keyId === "status").at(-1);
    return last?.event === "setTile" ? last.valueText : undefined;
  };
  const press = (actionId: string) => runtime.handleMessage({ event: "keyDown", ...tile(actionId) });
  const file = opts.secretFile ?? secretFile;
  const path = typeof file === "string" ? file : file(claude.boundPort ?? 0);
  const token = claude.boundPort === null ? "" : (await readFile(path, "utf8")).trim().split(": ")[1]!;
  return { claude, runtime, logs, sent, shown, press, token, port: claude.boundPort! };
}

/** fetch() does not let a test set Host or Origin. */
function post(port: number, path: string, headers: OutgoingHttpHeaders, body = "{}") {
  let abort = () => {};
  const answer = new Promise<{ status: number; json: unknown }>((resolve, reject) => {
    const req = request({ host: "127.0.0.1", port, path, method: "POST", headers }, (res) => {
      let text = "";
      res.on("data", (c) => (text += c));
      res.on("end", () => resolve({ status: res.statusCode!, json: text ? JSON.parse(text) : null }));
    });
    req.on("error", reject);
    abort = () => req.destroy();
    req.end(body);
  });
  return Object.assign(answer, { abort: () => abort() });
}

const until = async (ok: () => boolean) => {
  for (let i = 0; i < 200 && !ok(); i++) await new Promise((r) => setTimeout(r, 10));
  expect(ok()).toBe(true);
};
const decision = (r: { json: unknown }) =>
  (r.json as { hookSpecificOutput?: { decision?: { behavior?: string } } }).hookSpecificOutput?.decision?.behavior;

test("refuses requests without the secret, from web pages and for other host names", async () => {
  const { port, token, shown } = await start();
  const auth = { "x-deckpult-token": token };
  const body = JSON.stringify({ tool_name: "Bash" });
  expect((await post(port, "/hook/permission", {}, body)).status).toBe(403);
  expect((await post(port, "/hook/permission", { "x-deckpult-token": "0".repeat(64) }, body)).status).toBe(403);
  expect((await post(port, "/hook/permission", { ...auth, origin: "https://evil.example" }, body)).status).toBe(403);
  expect((await post(port, "/hook/permission", { ...auth, origin: "null" }, body)).status).toBe(403);
  expect((await post(port, "/hook/permission", { ...auth, host: `evil.example:${port}` }, body)).status).toBe(403);
  expect((await post(port, "/hook/other", auth)).status).toBe(404);
  expect((await post(port, "/hook/stop", auth, "[1]")).status).toBe(400);
  expect((await post(port, "/hook/stop", auth, "{")).status).toBe(400);
  expect(shown()).toBe("Idle");
  expect((await post(port, "/hook/stop", auth)).status).toBe(200);
});

test("refuses a body over the limit, announced or not, and keeps running", async () => {
  const { port, token } = await start();
  const big = JSON.stringify({ x: "a".repeat(MAX_HOOK_BODY) });
  // Only the headers: the answer comes before the body, and a client still sending one may see a closed connection instead.
  expect((await post(port, "/hook/stop", { "x-deckpult-token": token, "content-length": big.length })).status).toBe(413);
  const chunked = await post(port, "/hook/stop", { "x-deckpult-token": token, "transfer-encoding": "chunked" }, big).catch(() => null);
  expect(chunked?.status ?? 413).toBe(413);
  expect((await post(port, "/hook/stop", { "x-deckpult-token": token })).status).toBe(200);
});

test("the secret file is readable by this user only and new on every start", async () => {
  const { runtime, token } = await start();
  expect((await stat(secretFile)).mode & 0o777).toBe(0o600);
  expect((await stat(join(folder, "sub"))).mode & 0o777).toBe(0o700);
  await runtime.stopAll();
  expect((await start()).token).not.toBe(token);
});

test("two sessions wait side by side and each gets its own answer", async () => {
  const { port, token, shown, press } = await start();
  const auth = { "x-deckpult-token": token };
  const ask = (session_id: string, tool_name: string, cwd: string) =>
    post(port, "/hook/permission", auth, JSON.stringify({ session_id, tool_name, cwd }));
  const first = ask("s1", "Bash", "/work/alpha");
  await until(() => shown() === "Approve Bash · alpha");
  const second = ask("s2", "Edit", "/work/beta");
  await until(() => shown() === "Approve Bash · alpha (1/2)");
  await press("confirm");
  expect(decision(await first)).toBe("allow");
  expect(shown()).toBe("Approve Edit · beta");
  // The first session ending does not touch the second one's request.
  await post(port, "/hook/stop", auth, JSON.stringify({ session_id: "s1" }));
  expect(shown()).toBe("Approve Edit · beta");
  await press("stop");
  expect((await second).json).toEqual({
    hookSpecificOutput: {
      hookEventName: "PermissionRequest",
      decision: { behavior: "deny", message: "Stopped from DeckPult", interrupt: true },
    },
  });
});

test("the app shows the waiting request and can answer it, but not one that has gone", async () => {
  const { port, token, sent, runtime } = await start({ approvals: { settleMs: 0, timeoutMs: 60_000 } });
  const auth = { "x-deckpult-token": token };
  const requests = () => sent.filter((m) => m.event === "request").map((m) => (m.event === "request" ? m.request : null));
  const answer = (requestId: string, verdict: "allow" | "deny") =>
    runtime.handleMessage({ event: "answerRequest", pluginId: "claude-code", requestId, verdict });
  const ask = (session_id: string, tool_input: object) =>
    post(port, "/hook/permission", auth, JSON.stringify({ session_id, tool_name: "Bash", cwd: "/work/alpha", tool_input }));

  const first = ask("s1", { command: "npm test", description: "Run the tests" });
  await until(() => requests().at(-1)?.detail === "npm test");
  const shownFirst = requests().at(-1)!;
  expect(shownFirst).toMatchObject({ title: "Approve Bash", source: "alpha", position: 1, count: 1 });
  expect(shownFirst.expiresInMs).toBeGreaterThan(50_000);
  const second = ask("s2", { command: "rm -rf build" });
  await until(() => requests().at(-1)?.count === 2);

  await answer(shownFirst.id, "deny");
  expect(decision(await first)).toBe("deny");
  await until(() => requests().at(-1)?.detail === "rm -rf build");
  // An answer to the first one again (a second click) must not reach the one now shown.
  await answer(shownFirst.id, "allow");
  await answer("nonsense", "allow");
  expect(requests().at(-1)?.detail).toBe("rm -rf build");
  await answer(requests().at(-1)!.id, "allow");
  expect(decision(await second)).toBe("allow");
  await until(() => requests().at(-1) === null);
});

test("a second tap right after Confirm does not approve the request that came up behind it", async () => {
  let now = 0;
  const { port, token, shown, press } = await start({ approvals: { settleMs: 400, now: () => now } });
  const ask = (tool_name: string) => post(port, "/hook/permission", { "x-deckpult-token": token }, JSON.stringify({ tool_name }));
  const first = ask("Read");
  await until(() => shown() === "Approve Read");
  const second = ask("Bash");
  await until(() => shown() === "Approve Read (1/2)");
  now = 1000;
  await press("confirm");
  now = 1100;
  await press("confirm");
  expect(decision(await first)).toBe("allow");
  expect(shown()).toBe("Approve Bash");
  now = 1500;
  await press("confirm");
  expect(decision(await second)).toBe("allow");
});

test("a hook that goes away takes its request off the deck; a timeout leaves the question to Claude", async () => {
  const { port, token, shown } = await start({ approvals: { settleMs: 0, timeoutMs: 300 } });
  const auth = { "x-deckpult-token": token };
  const gone = post(port, "/hook/permission", auth, JSON.stringify({ tool_name: "Bash" }));
  gone.catch(() => {});
  await until(() => shown() === "Approve Bash");
  gone.abort();
  await until(() => shown() === "Idle");
  expect((await post(port, "/hook/permission", auth, JSON.stringify({ tool_name: "Bash" }))).json).toEqual({});
  expect(shown()).toBe("Idle");
});

test("a request answered in Claude leaves the deck when its tool has run, or with the next prompt", async () => {
  const { port, token, shown, press } = await start();
  const send = (kind: string, body: object) => post(port, `/hook/${kind}`, { "x-deckpult-token": token }, JSON.stringify({ session_id: "s1", ...body }));
  const first = send("permission", { tool_name: "Bash", tool_input: { command: "npm test", description: "d" } });
  await until(() => shown() === "Approve Bash");
  const second = send("permission", { tool_name: "Edit", tool_input: { file_path: "/a" } });
  await until(() => shown() === "Approve Bash (1/2)");
  // Another command, or the same one in another session, is not the answer.
  await send("post-tool", { tool_name: "Bash", tool_input: { command: "ls" } });
  await send("post-tool", { session_id: "s2", tool_name: "Bash", tool_input: { command: "npm test", description: "d" } });
  expect(shown()).toBe("Approve Bash (1/2)");
  await send("post-tool", { tool_name: "Bash", tool_input: { description: "d", command: "npm test" }, tool_response: {} });
  expect((await first).json).toEqual({});
  expect(shown()).toBe("Approve Edit");
  await send("prompt", { prompt: "never mind" });
  expect((await second).json).toEqual({});
  expect(shown()).toBe("Working…");
  await press("confirm");
  await send("stop", {});
  await send("stop", { session_id: "s2" });
  expect(shown()).toBe("Idle");
});

test("closing DeckPult denies nothing, and Claude's own questions do not come to the deck", async () => {
  const { port, token, shown, runtime } = await start();
  const ask = (tool_name: string) => post(port, "/hook/permission", { "x-deckpult-token": token }, JSON.stringify({ tool_name }));
  expect((await ask("AskUserQuestion")).json).toEqual({});
  expect((await ask("ExitPlanMode")).json).toEqual({});
  const waiting = ask("Bash");
  await until(() => shown() === "Approve Bash");
  await runtime.stopAll();
  expect((await waiting).json).toEqual({});
});

test("without a Confirm tile on a deck Claude is not held up", async () => {
  const { port, token } = await start({}, false);
  expect((await post(port, "/hook/permission", { "x-deckpult-token": token }, JSON.stringify({ tool_name: "Bash" }))).json).toEqual({});
});

test("a taken port is reported, leaves the secret alone, and another port in the settings works", async () => {
  const blocker = createServer();
  await new Promise<void>((r) => blocker.listen(0, "127.0.0.1", r));
  cleanup.push(() => new Promise((r) => blocker.close(r)));
  const taken = (blocker.address() as { port: number }).port;

  const { claude, logs, shown, runtime } = await start({ hookPort: taken });
  expect(claude.boundPort).toBeNull();
  expect(logs.some((l) => l.startsWith("error: Claude Code hooks are off"))).toBe(true);
  expect(shown()).toBe("Hook port error");
  await expect(stat(secretFile)).rejects.toThrow();
  await runtime.stopAll();

  // Same plugin, port from the settings.
  const other = createClaudeCodePlugin({ secretFile });
  const second = new PluginRuntime(() => {}, () => {});
  second.register(other);
  cleanup.push(() => second.stopAll());
  await second.handleMessage({ event: "registered", devices: [], settings: { "claude-code": { hookPort: taken } } });
  expect(other.boundPort).toBeNull();
  const free = createServer();
  await new Promise<void>((r) => free.listen(0, "127.0.0.1", r));
  const port = (free.address() as { port: number }).port;
  await new Promise((r) => free.close(r));
  await second.handleMessage({ event: "settingsChanged", pluginId: "claude-code", settings: { hookPort: port } });
  expect(other.boundPort).toBe(port);
});

// Claude Code runs hook commands in a shell. This is the command the editor offers to copy.
test.skipIf(process.platform === "win32")("the command from the editor's snippet works, and is silent without DeckPult", async () => {
  const home = join(folder, "home with space");
  const run = (command: string) => {
    const child = promisify(execFile)("/bin/sh", ["-c", command], {
      env: { ...process.env, HOME: home, http_proxy: "http://127.0.0.1:1" },
    });
    child.child.stdin!.end(JSON.stringify({ session_id: "s", cwd: "/work/alpha", tool_name: "Bash" }));
    return child;
  };
  // The plugin's own file name for the port: the editor's command has to find it.
  const { port, shown, press, runtime } = await start({ secretFile: (p) => defaultSecretFile(p, home) });
  const answer = run(claudeHookCommand("permission", port, "macos"));
  await until(() => shown() === "Approve Bash · alpha");
  await press("confirm");
  expect(decision({ json: JSON.parse((await answer).stdout) })).toBe("allow");
  expect((await run(claudeHookCommand("stop", port, "macos"))).stdout).toBe("{}");
  await runtime.stopAll();
  expect((await run(claudeHookCommand("permission", port, "macos"))).stdout).toBe("");
});

test("each port keeps its secret in a file of its own, so a second copy of DeckPult leaves the first one's alone", async () => {
  const home = join(folder, "two-copies");
  const first = await start({ secretFile: (p) => defaultSecretFile(p, home) });
  const second = await start({ secretFile: (p) => defaultSecretFile(p, home) });
  expect(first.port).not.toBe(second.port);
  const read = (port: number) => readFile(defaultSecretFile(port, home), "utf8");
  const [a, b] = [await read(first.port), await read(second.port)];
  expect(a).not.toBe(b);
  const token = (line: string) => line.trim().split(": ")[1]!;
  // The first copy still accepts its own hooks after the second one started.
  expect((await post(first.port, "/hook/stop", { "x-deckpult-token": token(a) }, "{}")).status).toBe(200);
  expect((await post(first.port, "/hook/stop", { "x-deckpult-token": token(b) }, "{}")).status).toBe(403);
});

test("the default port keeps the file name older hook commands read", () => {
  expect(secretFileName(DEFAULT_HOOK_PORT)).toBe("claude-hook.header");
  expect(secretFileName(47900)).toBe("claude-hook-47900.header");
  for (const port of [DEFAULT_HOOK_PORT, 1, 47900, 65535]) expect(hookSecretFileName(port)).toBe(secretFileName(port));
  expect(defaultSecretFile(DEFAULT_HOOK_PORT, "/h")).toBe(join("/h", ".deckpult", "claude-hook.header"));
});

test("the deck opens the page with Confirm while a request waits, and only then", async () => {
  const { port, token, sent, press, runtime } = await start();
  const holds = () => sent.flatMap((m) => (m.event === "holdPage" ? [[m.deviceId, m.pageId]] : []));
  const ask = (tool_name: string) => post(port, "/hook/permission", { "x-deckpult-token": token }, JSON.stringify({ tool_name }));
  await post(port, "/hook/post-tool", { "x-deckpult-token": token }, "{}");
  expect(holds()).toEqual([]);
  const first = ask("Bash");
  await until(() => holds().length === 1);
  const second = ask("Edit");
  await until(() => sent.some((m) => m.event === "request" && m.request?.count === 2));
  await press("confirm");
  await first;
  expect(holds()).toEqual([["dp-1", "ai"]]);
  await press("cancel");
  await second;
  expect(holds()).toEqual([["dp-1", "ai"], ["dp-1", null]]);
  // The tile goes while a request waits: let the deck go too.
  const third = ask("Bash");
  await until(() => holds().length === 3);
  await runtime.handleMessage({ event: "willDisappear", deviceId: "dp-1", pageId: "ai", keyId: "confirm", pluginId: "claude-code", actionId: "confirm", params: {} });
  expect(holds().at(-1)).toEqual(["dp-1", null]);
  await press("cancel");
  await third;
});

const asks = (session_id: string, input: unknown) => ({ session_id, cwd: `/work/${session_id}`, tool_name: "mcp__ccd_turn__wrap_up", tool_input: input });
const mergeIt = { recap: "Done.", ask: "Merge it?", actions: [{ action: "merge" }, { label: "Not yet" }] };

test("a question comes up at the end of the turn and goes when the session goes on", async () => {
  const { claude, runtime, sent, shown, press } = await start();
  const lists = () => sent.filter((m) => m.event === "questions").map((m) => (m.event === "questions" ? m.questions : []));
  // An app that cannot show questions hears nothing of them.
  await claude.submitHookEvent("post-tool", asks("alpha", mergeIt));
  await claude.submitHookEvent("stop", { session_id: "alpha", hook_event_name: "Stop" });
  expect([lists(), shown()]).toEqual([[], "Idle"]);

  await runtime.handleMessage({ event: "registered", features: ["questions"], devices: [], settings: {} });
  await claude.submitHookEvent("prompt", { session_id: "alpha" });
  await claude.submitHookEvent("post-tool", asks("alpha", mergeIt));
  await claude.submitHookEvent("post-tool", { session_id: "alpha", tool_name: "Bash", tool_input: {} });
  expect(lists().flat()).toEqual([]);
  await claude.submitHookEvent("stop", { session_id: "alpha", hook_event_name: "Stop" });
  expect(lists().at(-1)).toMatchObject([
    { agent: "claude", sessionId: "alpha", project: "alpha", text: "Merge it?", answers: [{ text: "Merge", label: "", action: "merge" }, { text: "Not yet", label: "Not yet", action: "" }] },
  ]);
  expect(shown()).toBe("Question · alpha");
  await press("status");
  expect(sent.at(-1)).toEqual({ event: "openQuestion", pluginId: "claude-code", deviceId: "dp-1" });

  await claude.submitHookEvent("post-tool", asks("beta", { ask: "Go on?", actions: '[{"label":"Yes"}]' }));
  await claude.submitHookEvent("stop", { session_id: "beta", hook_event_name: "Stop" });
  expect(lists().at(-1)!.map((q) => q.text)).toEqual(["Merge it?", "Go on?"]);
  expect(shown()).toBe("Question · alpha (2)");

  // A tool request goes first; the questions come back after it.
  const waits = claude.submitHookEvent("permission", { session_id: "gamma", tool_name: "Bash", tool_input: { command: "ls" } });
  expect(lists().at(-1)).toEqual([]);
  await press("confirm");
  await waits;
  expect(lists().at(-1)).toHaveLength(2);

  await claude.submitHookEvent("prompt", { session_id: "alpha" });
  expect(lists().at(-1)!.map((q) => q.sessionId)).toEqual(["beta"]);
  await claude.submitHookEvent("stop", { session_id: "beta", hook_event_name: "SessionEnd" });
  expect(lists().at(-1)).toEqual([]);
});

test("a call without a question, or with buttons we do not know, asks nothing", async () => {
  const { claude, runtime, sent } = await start();
  await runtime.handleMessage({ event: "registered", features: ["questions"], devices: [], settings: {} });
  for (const input of [{ recap: "Done." }, { ask: "?", actions: [] }, { ask: "?", actions: [{ action: "launch" }] }, { ask: "?", actions: "no" }, { ask: "?", actions: [null] }, null]) {
    await claude.submitHookEvent("post-tool", asks("alpha", input));
    await claude.submitHookEvent("stop", { session_id: "alpha", hook_event_name: "Stop" });
  }
  expect(sent.filter((m) => m.event === "questions")).toEqual([]);
});

const ask = (text: string) => ({ questions: [{ question: text, options: ["Tea", "Coffee"] }] });
const antigravity = (name: string, id: string, args: unknown = ask("Tea or coffee?")) => ({
  conversationId: id,
  workspacePaths: ["/tmp/garden"],
  toolCall: { name, args },
});

async function startWithQuestions() {
  const s = await start();
  await s.runtime.handleMessage({ event: "registered", features: ["questions"], devices: [], settings: {} });
  const last = () => {
    const m = s.sent.filter((m) => m.event === "questions").at(-1);
    return m?.event === "questions" ? m.questions : [];
  };
  const hook = (path: string, body: object) => post(s.port, `/hook/${path}`, { "x-deckpult-token": s.token }, JSON.stringify(body));
  return { ...s, last, hook };
}

test("Codex permission requests are answered like Claude's, and Stop sends it no interrupt", async () => {
  const s = await start();
  const ask = () => post(s.port, "/hook/codex/permission", { "x-deckpult-token": s.token },
    JSON.stringify({ session_id: "c1", cwd: "/tmp/garden", tool_name: "Bash", tool_input: { command: "ls" } }));
  const first = ask();
  await until(() => s.shown()?.includes("Codex · garden") === true);
  await s.press("confirm");
  expect(decision(await first)).toBe("allow");
  const second = ask();
  await until(() => s.shown()?.includes("Bash") === true);
  await s.press("stop");
  const answer = (await second).json as { hookSpecificOutput: { decision: object } };
  expect(answer.hookSpecificOutput.decision).toMatchObject({ behavior: "deny" });
  expect(answer.hookSpecificOutput.decision).not.toHaveProperty("interrupt");
});

test("a question of Antigravity is shown without answers until its own tool has run", async () => {
  const s = await startWithQuestions();
  expect((await s.hook("antigravity/pre-tool", antigravity("run_command", "a1", {}))).json).toEqual({});
  expect(s.last()).toEqual([]);
  expect((await s.hook("antigravity/pre-tool", antigravity("ask_question", "a1"))).json).toEqual({});
  await until(() => s.last().length === 1);
  expect(s.last()[0]).toMatchObject({ agent: "antigravity", project: "Antigravity · garden", text: "Tea or coffee?", answers: [] });
  await s.hook("antigravity/post-tool", antigravity("view_file", "a1", {}));
  expect(s.last()).toHaveLength(1);
  // Answered (or skipped) in Antigravity.
  await s.hook("antigravity/post-tool", antigravity("ask_question", "a1"));
  await until(() => s.last().length === 0);
});

test("questions of two agents wait side by side, and each ends with its own session", async () => {
  const s = await startWithQuestions();
  await s.hook("antigravity/pre-tool", antigravity("ask_question", "same"));
  const claude = s.hook("permission", { session_id: "same", cwd: "/tmp/bench", tool_name: "AskUserQuestion", tool_input: ask("Blue?") });
  expect((await claude).json).toEqual({});
  await until(() => s.last().length === 2);
  expect(s.last().map((q) => q.agent)).toEqual(["antigravity", "claude"]);
  await s.hook("antigravity/stop", { conversationId: "same", hookEventName: "Stop" });
  await until(() => s.last().length === 1);
  await s.hook("prompt", { session_id: "same" });
  await until(() => s.last().length === 0);
});

test("a shown question whose hooks say no more goes by itself", async () => {
  let now = 0;
  const { Questions, SHOWN_FOR_MS } = await import("../../plugins/claude-code/questions.js");
  const questions = new Questions(() => now);
  questions.shown("antigravity", "a1", "/tmp/garden", "ask_question", ask("Tea?"));
  expect(questions.waiting).toHaveLength(1);
  now = SHOWN_FOR_MS;
  expect(questions.waiting).toEqual([]);
});
