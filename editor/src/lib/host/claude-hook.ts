// The part of ~/.claude/settings.json that connects Claude Code to the deck (docs/PLUGINS.md).

/** One hook command: posts the hook's input to the plugin and prints its answer for Claude. */
export function claudeHookCommand(kind: "pre-tool" | "stop", port: number): string {
  return [
    "curl -sf",
    // A proxy from the environment must never see the secret.
    '--noproxy "*"',
    '-H "Content-Type: application/json"',
    // Read from the file by curl itself: neither these settings nor a process list contain the secret.
    '-H @"$HOME/.deckpult/claude-hook.header"',
    `--data-binary @- http://127.0.0.1:${port}/hook/${kind}`,
    // Without DeckPult the hook says nothing, and Claude asks as usual.
    "|| true",
  ].join(" ");
}

export function claudeHookSettings(port: number): string {
  const hook = (kind: "pre-tool" | "stop") => ({ hooks: [{ type: "command", command: claudeHookCommand(kind, port) }] });
  return JSON.stringify({ hooks: { PreToolUse: [{ matcher: ".*", ...hook("pre-tool") }], Stop: [hook("stop")] } }, null, 2);
}
