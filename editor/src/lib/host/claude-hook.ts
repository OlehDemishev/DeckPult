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
export function claudeHookCommand(kind: HookKind, port: number, platform: Platform, agent: "" | "codex" = ""): string {
  const path = agent ? `${agent}/${kind}` : kind;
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
      `--data-binary "@-" http://127.0.0.1:${port}/hook/${path};`,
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
    `--data-binary @- http://127.0.0.1:${port}/hook/${path}`,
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

/** ~/.codex/hooks.json: the shape and the events of Claude Code, and the same requests on the deck. */
export function codexHookSettings(port: number, platform: Platform): string {
  // Codex allows its two closing events three seconds at most.
  const hook = (kind: HookKind, timeout: number) => [
    { hooks: [{ type: "command", command: claudeHookCommand(kind, port, platform, "codex"), timeout }] },
  ];
  return JSON.stringify(
    {
      hooks: {
        PermissionRequest: hook("permission", 300),
        PostToolUse: hook("post-tool", 5),
        UserPromptSubmit: hook("prompt", 5),
        Stop: hook("stop", 5),
        Interrupt: hook("stop", 3),
        SessionEnd: hook("stop", 3),
      },
    },
    null,
    2,
  );
}

/** Antigravity runs a hook in `sh`, on Windows in `cmd.exe`. */
export function antigravityHookCommand(kind: "pre-tool" | "post-tool" | "stop", port: number, platform: Platform): string {
  const send = `--data-binary @- http://127.0.0.1:${port}/hook/antigravity/${kind}`;
  const header = hookSecretFileName(port);
  return platform === "windows"
    ? `cd /d "%USERPROFILE%\\.deckpult" && curl.exe -sf --noproxy 127.0.0.1 -H "Content-Type: application/json" -H @${header} ${send} & exit /b 0`
    : `curl -sf --noproxy "*" -H "Content-Type: application/json" -H @"$HOME/.deckpult/${header}" ${send} || true`;
}

/** ~/.gemini/config/hooks.json: only its question tool and the end of a turn. It has no hook for permission prompts. */
export function antigravityHookSettings(port: number, platform: Platform): string {
  const hook = (kind: "pre-tool" | "post-tool" | "stop") => ({ type: "command", command: antigravityHookCommand(kind, port, platform), timeout: 5 });
  return JSON.stringify(
    {
      deckpult: {
        PreToolUse: [{ matcher: "ask_question", hooks: [hook("pre-tool")] }],
        PostToolUse: [{ matcher: "ask_question", hooks: [hook("post-tool")] }],
        Stop: [hook("stop")],
      },
    },
    null,
    2,
  );
}
