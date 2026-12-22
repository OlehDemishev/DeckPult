// The hook command the editor gives Windows users, run the way Claude Code runs it there: in Git Bash, or in PowerShell
// where Git Bash is not installed. Needs a real Windows; CI's Windows job runs this file.
import { spawn } from "node:child_process";
import { existsSync } from "node:fs";
import { mkdtemp, rm } from "node:fs/promises";
import { homedir, tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, beforeEach, describe, expect, test } from "vitest";
import { claudeHookCommand } from "../../editor/src/lib/host/claude-hook.js";
import { secretFileName, startHookServer, type HookServer } from "../../plugins/claude-code/hook-server.js";

const gitBash = join(process.env.ProgramFiles ?? "", "Git", "bin", "bash.exe");
const powershell = ["-NoProfile", "-NonInteractive", "-Command"];
const shells: Array<[string, string, string[]]> = [
  ["Git Bash", gitBash, ["-c"]],
  ["Windows PowerShell", "powershell.exe", powershell],
  ["PowerShell 7", "pwsh.exe", powershell],
];

describe.runIf(process.platform === "win32")("the Windows hook command", () => {
  let folder: string;
  let server: HookServer | undefined;
  let got: Array<{ kind: string; body: Record<string, unknown> }> = [];
  beforeEach(async () => {
    // A space and letters outside ASCII, as in a real user's folder.
    folder = await mkdtemp(join(tmpdir(), "Jörg Müller-"));
    got = [];
  });
  afterEach(async () => {
    await server?.close();
    server = undefined;
    await rm(folder, { recursive: true, force: true });
  });

  function run(shell: string, args: string[], command: string, input: string) {
    const drive = folder.slice(0, 2);
    const env = { ...process.env, USERPROFILE: folder, HOME: folder, HOMEDRIVE: drive, HOMEPATH: folder.slice(2) };
    return new Promise<{ code: number | null; out: string }>((resolve, reject) => {
      const child = spawn(shell, [...args, command], { env, stdio: ["pipe", "pipe", "inherit"], windowsHide: true });
      const out: Buffer[] = [];
      child.stdout.on("data", (d: Buffer) => out.push(d));
      child.on("error", reject);
      child.on("close", (code) => resolve({ code, out: Buffer.concat(out).toString("utf8") }));
      child.stdin.end(input);
    });
  }

  test.each(shells)("%s posts the input unchanged and prints the answer", async (_name, shell, args) => {
    if (shell === gitBash) expect(existsSync(gitBash)).toBe(true);
    const answer = { hookSpecificOutput: { decision: { behavior: "deny", message: "Відхилено, größer" } } };
    server = await startHookServer(0, async (kind, body) => {
      got.push({ kind, body });
      return answer;
    }, (port) => join(folder, ".deckpult", secretFileName(port)));
    const body = { session_id: "s", tool_name: "Bash", tool_input: { command: 'echo "Привіт, größer" | cat && ls *\n' } };
    const result = await run(shell, args, claudeHookCommand("permission", server.port, "windows"), JSON.stringify(body));
    expect(got).toEqual([{ kind: "permission", body }]);
    expect(JSON.parse(result.out)).toEqual(answer);
    expect(result.code).toBe(0);
  }, 60_000);

  test.each(shells)("%s says nothing and succeeds while DeckPult is not running", async (_name, shell, args) => {
    server = await startHookServer(0, async () => ({}), (port) => join(folder, ".deckpult", secretFileName(port)));
    const command = claudeHookCommand("stop", server.port, "windows");
    await server.close();
    server = undefined;
    expect(await run(shell, args, command, "{}")).toEqual({ code: 0, out: "" });
  }, 60_000);

  test("the plugin writes its secret where the command looks for it", () => {
    expect(homedir().toLowerCase()).toBe(process.env.USERPROFILE!.toLowerCase());
  });
});
