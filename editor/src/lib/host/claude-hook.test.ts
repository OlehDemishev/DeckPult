import { describe, expect, it } from "vitest";
import { claudeHookCommand, claudeHookSettings, hookPortFrom } from "./claude-hook";

describe("Claude Code hook snippet", () => {
  it("reads the default port's secret from the file older snippets name", () => {
    expect(claudeHookCommand("permission", 47832)).toContain('-H @"$HOME/.deckpult/claude-hook.header"');
  });

  it("reads another port's secret from that port's own file", () => {
    const command = claudeHookCommand("stop", 47900);
    expect(command).toContain('-H @"$HOME/.deckpult/claude-hook-47900.header"');
    expect(command).toContain("http://127.0.0.1:47900/hook/stop");
  });

  it("asks the deck only when Claude asks for permission, never before every tool", () => {
    const { hooks } = JSON.parse(claudeHookSettings(47832));
    expect(Object.keys(hooks)).toEqual(["PermissionRequest", "PostToolUse", "UserPromptSubmit", "Stop", "SessionEnd"]);
    expect(hooks.PermissionRequest[0].hooks[0]).toMatchObject({ timeout: 300 });
    expect(hooks.PostToolUse[0].hooks[0]).toMatchObject({ timeout: 5 });
  });

  it("uses the port the plugin uses for a settings value", () => {
    expect(hookPortFrom("47900")).toBe(47900);
    for (const bad of [undefined, "", "abc", 0, -1, 70000, 1.5]) expect(hookPortFrom(bad)).toBe(47832);
    expect(claudeHookSettings(hookPortFrom(70000))).toContain("127.0.0.1:47832/");
  });
});
