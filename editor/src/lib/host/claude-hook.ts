// The part of ~/.claude/settings.json that connects Claude Code to the deck (docs/PLUGINS.md).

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
export function claudeHookCommand(kind: HookKind, port: number): string {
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

export function claudeHookSettings(port: number): string {
  // Only a permission request waits for a key; the others report and must not hold Claude up.
  const hook = (kind: HookKind) => [
    { hooks: [{ type: "command", command: claudeHookCommand(kind, port), timeout: kind === "permission" ? 300 : 5 }] },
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
