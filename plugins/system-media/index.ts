// System & Media plugin: CPU, RAM, Volume, Now Playing widgets + playback controls.
import { execFile } from "node:child_process";
import { cpus, freemem, loadavg, totalmem } from "node:os";
import { promisify } from "node:util";
import type { DeckPultPlugin, KeyActionEvent, PluginContext, PluginManifest } from "../../plugin-host/src/sdk.js";

const execFileAsync = promisify(execFile);

export interface SystemMediaDriver {
  cpuPercent(): number;
  memoryPercent(): number;
  getVolume(): Promise<{ percent: number; muted: boolean }>;
  setVolume(percent: number, muted?: boolean): Promise<{ percent: number; muted: boolean }>;
  nowPlaying(): Promise<string>;
  mediaControl(action: "play_pause" | "next" | "prev"): Promise<void>;
}

const defaultDriver: SystemMediaDriver = {
  cpuPercent() {
    const cores = Math.max(1, cpus().length);
    return Math.min(100, Math.max(0, Math.round((loadavg()[0]! / cores) * 100)));
  },
  memoryPercent() {
    const total = Math.max(1, totalmem());
    return Math.min(100, Math.max(0, Math.round(((total - freemem()) / total) * 100)));
  },
  async getVolume() {
    if (process.platform === "darwin") {
      const { stdout } = await execFileAsync("/usr/bin/osascript", ["-e", "get volume settings"]);
      const vol = /output volume:(\d+)/i.exec(stdout);
      const muted = /output muted:true/i.test(stdout);
      return { percent: vol ? Number(vol[1]) : 50, muted };
    }
    return { percent: 50, muted: false };
  },
  async setVolume(percent, muted = false) {
    const clamped = Math.max(0, Math.min(100, Math.round(percent)));
    if (process.platform === "darwin") {
      await execFileAsync("/usr/bin/osascript", [
        "-e",
        `set volume output volume ${clamped} output muted ${muted ? "true" : "false"}`,
      ]);
    }
    return { percent: clamped, muted };
  },
  async nowPlaying() {
    if (process.platform === "darwin") {
      const script =
        'if application "Spotify" is running then tell application "Spotify" to if player state is playing then return name of current track\n' +
        'if application "Music" is running then tell application "Music" to if player state is playing then return name of current track\n' +
        'return ""';
      try {
        const { stdout } = await execFileAsync("/usr/bin/osascript", ["-e", script]);
        return stdout.trim();
      } catch {
        return "";
      }
    }
    return "";
  },
  async mediaControl(action) {
    if (process.platform !== "darwin") return;
    const cmd = action === "play_pause" ? "playpause" : action === "next" ? "next track" : "previous track";
    const script =
      `if application "Spotify" is running then\n  tell application "Spotify" to ${cmd}\n` +
      `else if application "Music" is running then\n  tell application "Music" to ${cmd}\nend if`;
    await execFileAsync("/usr/bin/osascript", ["-e", script]);
  },
};

export const SYSTEM_MEDIA_MANIFEST: PluginManifest = {
  id: "system-media",
  name: "System & Media",
  version: "0.5.0",
  description: "Live CPU, RAM, Volume and Now Playing tiles plus playback controls.",
  actions: [
    { id: "cpu", name: "CPU monitor", description: "Live CPU usage meter", isWidget: true, params: [] },
    { id: "ram", name: "Memory monitor", description: "Live RAM usage meter", isWidget: true, params: [] },
    { id: "volume", name: "Volume dial / meter", description: "Live volume; drag encoder to adjust, tap to mute", isWidget: true, supportsEncoder: true, params: [] },
    { id: "now_playing", name: "Now playing", description: "Shows current Spotify or Apple Music track; tap to play/pause", isWidget: true, params: [] },
    { id: "play_pause", name: "Play / Pause", description: "Toggle media playback", params: [] },
    { id: "next", name: "Next track", description: "Skip to next track", params: [] },
    { id: "prev", name: "Previous track", description: "Go to previous track", params: [] },
  ],
  settings: [],
};

export function createSystemMediaPlugin(driver: SystemMediaDriver = defaultDriver): DeckPultPlugin {
  const watched = new Map<string, KeyActionEvent>();
  let ctxRef: PluginContext | null = null;
  let timer: ReturnType<typeof setInterval> | undefined;

  async function updateTile(ev: KeyActionEvent) {
    if (!ctxRef) return;
    if (ev.actionId === "cpu") {
      const pct = driver.cpuPercent();
      ctxRef.setTile({ deviceId: ev.deviceId, pageId: ev.pageId, keyId: ev.keyId, valueText: `${pct}%`, progress: pct / 100 });
    } else if (ev.actionId === "ram") {
      const pct = driver.memoryPercent();
      ctxRef.setTile({ deviceId: ev.deviceId, pageId: ev.pageId, keyId: ev.keyId, valueText: `${pct}%`, progress: pct / 100 });
    } else if (ev.actionId === "volume") {
      const v = await driver.getVolume();
      ctxRef.setTile({
        deviceId: ev.deviceId,
        pageId: ev.pageId,
        keyId: ev.keyId,
        valueText: v.muted ? "Muted" : `${v.percent}%`,
        progress: v.muted ? 0 : v.percent / 100,
      });
    } else if (ev.actionId === "now_playing") {
      const title = await driver.nowPlaying();
      ctxRef.setTile({ deviceId: ev.deviceId, pageId: ev.pageId, keyId: ev.keyId, valueText: (title || "Stopped").slice(0, 31) });
    }
  }

  return {
    manifest: SYSTEM_MEDIA_MANIFEST,
    onStart(ctx) {
      ctxRef = ctx;
      timer = setInterval(() => {
        for (const ev of watched.values()) void updateTile(ev);
      }, 3000);
    },
    onStop() {
      clearInterval(timer);
    },
    async onWillAppear(_ctx, ev) {
      watched.set(`${ev.deviceId}/${ev.pageId}/${ev.keyId}`, ev);
      await updateTile(ev);
    },
    onWillDisappear(_ctx, ev) {
      watched.delete(`${ev.deviceId}/${ev.pageId}/${ev.keyId}`);
    },
    async onKeyDown(_ctx, ev) {
      if (ev.actionId === "volume") {
        const cur = await driver.getVolume();
        await driver.setVolume(cur.percent, !cur.muted);
        await updateTile(ev);
      } else if (ev.actionId === "now_playing" || ev.actionId === "play_pause") {
        await driver.mediaControl("play_pause");
      } else if (ev.actionId === "next" || ev.actionId === "prev") {
        await driver.mediaControl(ev.actionId);
      }
    },
    async onEncoder(_ctx, ev) {
      if (ev.actionId !== "volume") return;
      const cur = await driver.getVolume();
      if (ev.pressed) await driver.setVolume(cur.percent, !cur.muted);
      else await driver.setVolume(cur.percent + ev.delta * 5, false);
      await updateTile(ev);
    },
  };
}
