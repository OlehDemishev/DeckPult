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
  name: "Gemini & AI Prompt",
  version: "0.5.0",
  description: "Gemini CLI status, usage limits, and quick AI prompts for Gemini, Claude, or ChatGPT.",
  actions: [
    { id: "status", name: "Gemini CLI status", description: "Live Gemini CLI session status & limits", isWidget: true, params: [] },
    {
      id: "quick_prompt",
      name: "Quick AI prompt",
      description: "Send a saved prompt directly to Gemini, Claude, or ChatGPT",
      params: [
        {
          key: "provider",
          label: "AI provider",
          type: "select",
          defaultValue: "gemini",
          options: [
            { value: "gemini", label: "Gemini" },
            { value: "claude", label: "Claude" },
            { value: "chatgpt", label: "ChatGPT" },
          ],
        },
        { key: "prompt", label: "Prompt text", type: "textarea", required: true, placeholder: "Summarize this for me:" },
      ],
    },
  ],
  settings: [
    { key: "statusPath", label: "Gemini status JSON path (optional)", type: "text", placeholder: "~/.gemini/deckpult-status.json" },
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
    let text = "Ready";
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
