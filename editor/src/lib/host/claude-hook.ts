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

/** One hook command: posts the hook's input to the plugin and prints its answer for Claude. */
export function claudeHookCommand(kind: "pre-tool" | "stop", port: number): string {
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
  const hook = (kind: "pre-tool" | "stop") => ({ hooks: [{ type: "command", command: claudeHookCommand(kind, port) }] });
  return JSON.stringify({ hooks: { PreToolUse: [{ matcher: ".*", ...hook("pre-tool") }], Stop: [hook("stop")] } }, null, 2);
}
