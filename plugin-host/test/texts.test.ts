// Golden rule 7: no UI text in the plugins, only keys of i18n/{en,de,uk}.json.
import { globSync, readFileSync } from "node:fs";
import { fileURLToPath } from "node:url";
import { describe, expect, test } from "vitest";
import { createClaudeCodePlugin } from "../../plugins/claude-code/index.js";
import { SMART_HOME_MANIFEST } from "../../plugins/smart-home/index.js";
import { PluginRuntime } from "../src/host.js";
import { registerFirstPartyPlugins } from "../src/index.js";
import type { PluginManifest, PluginToHostMessage, SchemaField } from "../src/sdk.js";
import { CATALOGS, createTranslate, fitValue, MAX_VALUE_BYTES, type TextKey } from "../src/text.js";

function textsOf(m: PluginManifest): string[] {
  const field = (f: SchemaField) => [f.label, ...(f.placeholder === undefined ? [] : [f.placeholder]), ...(f.options ?? []).map((o) => o.label)];
  return [m.name, m.description, ...m.actions.flatMap((a) => [a.name, a.description, ...a.params.flatMap(field)]), ...m.settings.flatMap(field)];
}

function manifests(): PluginManifest[] {
  const runtime = new PluginRuntime(() => {});
  registerFirstPartyPlugins(runtime);
  // The plugin itself leaves out the Matter action while there is no controller.
  return [...runtime.manifests().filter((m) => m.id !== "smart-home"), SMART_HOME_MANIFEST];
}

describe("plugin texts", () => {
  test("every text of a manifest is a key with a text in all languages", () => {
    expect(manifests()).toHaveLength(6);
    for (const manifest of manifests()) {
      for (const text of textsOf(manifest)) {
        expect(text.startsWith(`plugin.${manifest.id}.`), text).toBe(true);
        for (const [language, catalog] of Object.entries(CATALOGS)) expect(catalog[text as TextKey], `${language}: ${text}`).toBeTruthy();
      }
    }
  });

  test("the catalogs hold no plugin text that nothing uses", () => {
    const root = fileURLToPath(new URL("../../plugins/", import.meta.url));
    const source = globSync("**/*.ts", { cwd: root }).map((f) => readFileSync(root + f, "utf8")).join("\n");
    const keys = Object.keys(CATALOGS.en).filter((k) => k.startsWith("plugin."));
    expect(keys.filter((k) => !source.includes(`"${k}"`))).toEqual([]);
  });

  test("tile texts fit on the deck in every language", () => {
    for (const [language, catalog] of Object.entries(CATALOGS)) {
      for (const [key, text] of Object.entries(catalog).filter(([k]) => /^plugin\..*\.tile\./.test(k))) {
        const fixed = text.replace(/\{\w+\}/g, "");
        // A text with a placeholder leaves room for what goes in.
        expect(Buffer.byteLength(fixed), `${language}: ${key}`).toBeLessThanOrEqual(fixed === text ? MAX_VALUE_BYTES : 20);
      }
    }
  });

  test("falls back to English for a language without a catalog and leaves unknown placeholders", () => {
    expect(createTranslate("fr")("plugin.claude-code.tile.idle")).toBe("Idle");
    expect(createTranslate("toString")("plugin.claude-code.tile.idle")).toBe("Idle");
    expect(createTranslate()("plugin.claude-code.tile.approve")).toBe("Approve {tool}");
    expect(createTranslate("de")("plugin.claude-code.tile.approve", { tool: "{tool}" })).toBe("Freigabe: {tool}");
  });

  test("cuts by bytes, between characters, and keeps the end", () => {
    expect(fitValue("Схвалити Схвалити")).toBe("Схвалити Схвалит");
    expect(fitValue("Схвалити Схвалити", " (1/2)")).toBe("Схвалити Схва (1/2)");
    expect(fitValue("a".repeat(30) + "😀")).toBe("a".repeat(30));
  });
});

test("the app's language reaches the tiles and the answers for Claude Code", async () => {
  const sent: PluginToHostMessage[] = [];
  const runtime = new PluginRuntime((m) => sent.push(m));
  const claude = createClaudeCodePlugin({ hookPort: -1, approvals: { settleMs: 0 } });
  runtime.register(claude);
  const shown = () => sent.flatMap((m) => (m.event === "setTile" ? [m.valueText] : [])).at(-1);
  const tile = (actionId: string) => ({ deviceId: "dp-1", pageId: "p", keyId: actionId, pluginId: "claude-code", actionId, params: {} });
  await runtime.handleMessage({ event: "registered", language: "uk", devices: [], settings: {} });
  await runtime.handleMessage({ event: "willAppear", ...tile("status") });
  await runtime.handleMessage({ event: "willAppear", ...tile("confirm") });
  expect(shown()).toBe("Очікує");

  const first = claude.submitHookEvent("pre-tool", { session_id: "a", cwd: "/work/alpha" });
  expect(shown()).toBe("Дозвіл: дія · alpha");
  const second = claude.submitHookEvent("pre-tool", { session_id: "b", tool_name: "Bash" });
  expect(shown()).toBe("Дозвіл: дія · a (1/2)");
  await runtime.handleMessage({ event: "keyDown", ...tile("cancel") });
  expect(await first).toMatchObject({ hookSpecificOutput: { permissionDecisionReason: "Відхилено на DeckPult" } });
  await runtime.handleMessage({ event: "keyDown", ...tile("stop") });
  expect(await second).toMatchObject({ continue: false, stopReason: "Зупинено на DeckPult" });
  await runtime.stopAll();
});
