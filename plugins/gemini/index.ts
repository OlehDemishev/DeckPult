// Gemini plugin (D-063): Gemini CLI session status, usage limits, and generic Quick AI Prompt action.
import { execFile } from "node:child_process";
import { readFile } from "node:fs/promises";
import { homedir } from "node:os";
import { join } from "node:path";
import { promisify } from "node:util";
import type { DeckPultPlugin, KeyActionEvent, PluginContext, PluginManifest } from "../../plugin-host/src/sdk.js";

const execFileAsync = promisify(execFile);

export interface GeminiDriver {
  readStatusFile(path: string): Promise<string>;
  openTarget(target: string, prompt: string): Promise<void>;
}

const defaultDriver: GeminiDriver = {
  readStatusFile: (p) => readFile(p, "utf8"),
  async openTarget(target, prompt) {
    const encoded = encodeURIComponent(prompt);
    const url =
      target === "claude"
        ? `https://claude.ai/new?q=${encoded}`
        : target === "chatgpt"
          ? `https://chatgpt.com/?q=${encoded}`
          : `https://gemini.google.com/app?q=${encoded}`;
    if (process.platform === "darwin") {
      await execFileAsync("/usr/bin/open", [url]);
    } else if (process.platform === "win32") {
      await execFileAsync("cmd.exe", ["/c", "start", "", url]);
    }
  },
};

export const GEMINI_MANIFEST: PluginManifest = {
  id: "gemini",
  name: "plugin.gemini.name",
  version: "0.5.0",
  description: "plugin.gemini.desc",
  actions: [
    { id: "status", name: "plugin.gemini.action.status.name", description: "plugin.gemini.action.status.desc", isWidget: true, params: [] },
    {
      id: "quick_prompt",
      name: "plugin.gemini.action.quick_prompt.name",
      description: "plugin.gemini.action.quick_prompt.desc",
      params: [
        {
          key: "provider",
          label: "plugin.gemini.action.quick_prompt.param.provider.label",
          type: "select",
          defaultValue: "gemini",
          options: [
            { value: "gemini", label: "plugin.gemini.action.quick_prompt.param.provider.option.gemini" },
            { value: "claude", label: "plugin.gemini.action.quick_prompt.param.provider.option.claude" },
            { value: "chatgpt", label: "plugin.gemini.action.quick_prompt.param.provider.option.chatgpt" },
          ],
        },
        { key: "prompt", label: "plugin.gemini.action.quick_prompt.param.prompt.label", type: "textarea", required: true, placeholder: "plugin.gemini.action.quick_prompt.param.prompt.placeholder" },
      ],
    },
  ],
  settings: [
    { key: "statusPath", label: "plugin.gemini.setting.statusPath.label", type: "text", placeholder: "plugin.gemini.setting.statusPath.placeholder" },
  ],
};

export function createGeminiPlugin(driver: GeminiDriver = defaultDriver): DeckPultPlugin {
  const statusTiles = new Map<string, KeyActionEvent>();
  let ctxRef: PluginContext | null = null;
  let timer: ReturnType<typeof setInterval> | undefined;

  async function refresh() {
    if (!ctxRef || statusTiles.size === 0) return;
    const raw = String(ctxRef.getSettings().statusPath ?? "").trim() || join(homedir(), ".gemini", "deckpult-status.json");
    const path = raw.startsWith("~/") ? join(homedir(), raw.slice(2)) : raw;
    let text = ctxRef.t("plugin.gemini.tile.ready");
    let progress: number | undefined;
    try {
      const parsed = JSON.parse(await driver.readStatusFile(path)) as { status?: string; usedPercent?: number };
      if (parsed.status) text = String(parsed.status).slice(0, 31);
      if (typeof parsed.usedPercent === "number" && Number.isFinite(parsed.usedPercent)) {
        const clamped = Math.max(0, Math.min(100, Math.round(parsed.usedPercent)));
        progress = clamped / 100;
        if (!parsed.status) text = `${clamped}%`;
      }
    } catch {
      // No status file yet: show Ready.
    }
    for (const tile of statusTiles.values()) {
      ctxRef.setTile({
        deviceId: tile.deviceId,
        pageId: tile.pageId,
        keyId: tile.keyId,
        valueText: text,
        ...(progress !== undefined ? { progress } : {}),
      });
    }
  }

  return {
    manifest: GEMINI_MANIFEST,
    onStart(ctx) {
      ctxRef = ctx;
      timer = setInterval(() => void refresh(), 15_000);
    },
    onStop() {
      clearInterval(timer);
    },
    async onWillAppear(_ctx, ev) {
      if (ev.actionId === "status") {
        statusTiles.set(`${ev.deviceId}/${ev.pageId}/${ev.keyId}`, ev);
        await refresh();
      }
    },
    onWillDisappear(_ctx, ev) {
      statusTiles.delete(`${ev.deviceId}/${ev.pageId}/${ev.keyId}`);
    },
    async onKeyDown(_ctx, ev) {
      if (ev.actionId === "quick_prompt") {
        const provider = String(ev.params.provider ?? "gemini");
        const prompt = String(ev.params.prompt ?? "").trim();
        if (prompt) await driver.openTarget(provider, prompt);
      } else if (ev.actionId === "status") {
        await refresh();
      }
    },
  };
}
