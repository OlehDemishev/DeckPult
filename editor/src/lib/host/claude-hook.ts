// The part of ~/.claude/settings.json that connects Claude Code to the deck (docs/PLUGINS.md).

type Platform = "macos" | "windows";

/** The plugin's default hook port; it keeps the secret in `claude-hook.header`, any other port in a file of its own. */
export const DEFAULT_HOOK_PORT = 47832;

/** The port the plugin really uses for a settings value: like `portFrom` in `plugins/claude-code/index.ts`. */
export function hookPortFrom(value: unknown): number {
  const port = Number(value);
  return Number.isInteger(port) && port > 0 && port < 65536 ? port : DEFAULT_HOOK_PORT;
}

/** Keep in step with `secretFileName` in `plugins/claude-code/hook-server.ts`. */
export function hookSecretFileName(port: number): string {
  return port === DEFAULT_HOOK_PORT ? "claude-hook.header" : `claude-hook-${port}.header`;
}

type HookKind = "permission" | "post-tool" | "prompt" | "stop";

/** One hook command: posts the hook's input to the plugin and prints its answer for Claude. */
export function claudeHookCommand(kind: HookKind, port: number, platform: Platform): string {
  if (platform === "windows") {
    // Claude Code runs it in Git Bash or, where that is not installed, in PowerShell, so it has to mean the same in both:
    // `curl.exe` (in PowerShell 5 `curl` is something else), `$HOME` inside double quotes, and `;` instead of `||`.
    // No `*` for the proxy: Git's curl would take it for file names. `cd` first: Git's curl cannot open a file whose path has
    // letters outside the system's code page (a user "Jörg" on a Russian Windows), but the file's own name it can.
    return [
      'cd "$HOME/.deckpult";',
      "curl.exe -sf",
      "--noproxy 127.0.0.1",
      '-H "Content-Type: application/json"',
      `-H "@${hookSecretFileName(port)}"`,
      `--data-binary "@-" http://127.0.0.1:${port}/hook/${kind};`,
      "exit 0",
    ].join(" ");
  }
  return [
    "curl -sf",
    // A proxy from the environment must never see the secret.
    '--noproxy "*"',
    '-H "Content-Type: application/json"',
    // Read from the file by curl itself: neither these settings nor a process list contain the secret.
    `-H @"$HOME/.deckpult/${hookSecretFileName(port)}"`,
    `--data-binary @- http://127.0.0.1:${port}/hook/${kind}`,
    // Without DeckPult the hook says nothing, and Claude asks as usual.
    "|| true",
  ].join(" ");
}

export function claudeHookSettings(port: number, platform: Platform): string {
  // Only a permission request waits for a key; the others report and must not hold Claude up.
  const hook = (kind: HookKind) => [
    { hooks: [{ type: "command", command: claudeHookCommand(kind, port, platform), timeout: kind === "permission" ? 300 : 5 }] },
  ];
  return JSON.stringify(
    {
      hooks: {
        PermissionRequest: hook("permission"),
        PostToolUse: hook("post-tool"),
        UserPromptSubmit: hook("prompt"),
        Stop: hook("stop"),
        SessionEnd: hook("stop"),
      },
    },
    null,
    2,
  );
}
