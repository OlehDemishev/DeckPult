// System & Media plugin: CPU, RAM, Volume, Now Playing widgets + playback controls.
import { execFile } from "node:child_process";
import { cpus, freemem, totalmem } from "node:os";
import { promisify } from "node:util";
import type { DeckPultPlugin, KeyActionEvent, PluginContext, PluginManifest } from "../../plugin-host/src/sdk.js";

const execFileAsync = promisify(execFile);

export interface SystemMediaDriver {
  cpuPercent(): number;
  memoryPercent(): number | Promise<number>;
  getVolume(): Promise<{ percent: number; muted: boolean }>;
  setVolume(percent: number, muted?: boolean): Promise<{ percent: number; muted: boolean }>;
  nowPlaying(): Promise<string>;
  mediaControl(action: "play_pause" | "next" | "prev"): Promise<void>;
}

type CpuTimes = { idle: number; total: number };

function cpuTimes(): CpuTimes {
  let idle = 0;
  let total = 0;
  for (const { times } of cpus()) {
    idle += times.idle;
    total += times.user + times.nice + times.sys + times.idle + times.irq;
  }
  return { idle, total };
}

/** The share of time the processors were busy between two readings. The load average is no percentage: it counts waiting work. */
export function busyPercent(before: CpuTimes, after: CpuTimes): number {
  const total = after.total - before.total;
  if (total <= 0) return 0;
  return Math.min(100, Math.max(0, Math.round((1 - (after.idle - before.idle) / total) * 100)));
}

/**
 * Memory in use as Activity Monitor counts it: app memory (anonymous pages that cannot be purged), wired and compressed.
 * Node's `freemem()` on macOS counts only completely free pages, so cached files made it look 99 % full.
 */
export function usedMemoryPercent(vmStat: string, totalBytes: number): number | null {
  const pageSize = Number(/page size of (\d+) bytes/.exec(vmStat)?.[1]);
  const pages = (name: string) => Number(new RegExp(`^${name}:\\s+(\\d+)`, "m").exec(vmStat)?.[1] ?? NaN);
  const anonymous = pages("Anonymous pages");
  const app = Number.isFinite(anonymous) ? anonymous - (pages("Pages purgeable") || 0) : pages("Pages active");
  const used = (app + pages("Pages wired down") + (pages("Pages occupied by compressor") || 0)) * pageSize;
  if (!Number.isFinite(used) || totalBytes <= 0) return null;
  return Math.min(100, Math.max(0, Math.round((used / totalBytes) * 100)));
}

/** Players the plugin asks, in this order. Spotify's script words are only known where Spotify is installed. */
export const PLAYERS = ["Spotify", "Music"] as const;
export type Player = (typeof PLAYERS)[number];

/** Names the running players. Needs no player's dictionary, so it compiles on every Mac. */
export const RUNNING_PLAYERS_SCRIPT = PLAYERS.map((p) => `if application "${p}" is running then log "${p}"`).join("\n");

/** A script for one player only: one that names a missing application does not compile, and the whole script fails. */
export function playerScript(player: Player, what: "title" | "play_pause" | "next" | "prev"): string {
  const tell = `tell application "${player}" to`;
  switch (what) {
    case "title":
      return `${tell} if player state is playing then return name of current track\nreturn ""`;
    case "play_pause":
      return `${tell} playpause`;
    case "next":
      return `${tell} next track`;
    case "prev":
      return `${tell} previous track`;
  }
}

async function osascript(script: string): Promise<{ stdout: string; stderr: string }> {
  return execFileAsync("/usr/bin/osascript", ["-e", script]);
}

/** `log` writes to stderr, one line each. */
async function runningPlayers(): Promise<Player[]> {
  const { stderr } = await osascript(RUNNING_PLAYERS_SCRIPT);
  const names = new Set(stderr.split("\n").map((l) => l.trim()));
  return PLAYERS.filter((p) => names.has(p));
}

let lastCpu: CpuTimes = cpuTimes();

const defaultDriver: SystemMediaDriver = {
  cpuPercent() {
    const now = cpuTimes();
    const pct = busyPercent(lastCpu, now);
    lastCpu = now;
    return pct;
  },
  async memoryPercent() {
    if (process.platform === "darwin") {
      try {
        const { stdout } = await execFileAsync("/usr/bin/vm_stat");
        const pct = usedMemoryPercent(stdout, totalmem());
        if (pct !== null) return pct;
      } catch {
        // fall through to Node's figure
      }
    }
    const total = Math.max(1, totalmem());
    return Math.min(100, Math.max(0, Math.round(((total - freemem()) / total) * 100)));
  },
  async getVolume() {
    if (process.platform === "darwin") {
      const { stdout } = await osascript("get volume settings");
      const vol = /output volume:(\d+)/i.exec(stdout);
      const muted = /output muted:true/i.test(stdout);
      return { percent: vol ? Number(vol[1]) : 50, muted };
    }
    return { percent: 50, muted: false };
  },
  async setVolume(percent, muted = false) {
    const clamped = Math.max(0, Math.min(100, Math.round(percent)));
    if (process.platform === "darwin") {
      await osascript(`set volume output volume ${clamped} output muted ${muted ? "true" : "false"}`);
    }
    return { percent: clamped, muted };
  },
  async nowPlaying() {
    if (process.platform !== "darwin") return "";
    try {
      for (const player of await runningPlayers()) {
        const title = (await osascript(playerScript(player, "title"))).stdout.trim();
        if (title) return title;
      }
    } catch {
      // A player that quit in between, or no permission to ask it.
    }
    return "";
  },
  async mediaControl(action) {
    if (process.platform !== "darwin") return;
    const [player] = await runningPlayers();
    if (player) await osascript(playerScript(player, action));
  },
};

export const SYSTEM_MEDIA_MANIFEST: PluginManifest = {
  id: "system-media",
  name: "plugin.system-media.name",
  version: "0.5.0",
  description: "plugin.system-media.desc",
  actions: [
    { id: "cpu", name: "plugin.system-media.action.cpu.name", description: "plugin.system-media.action.cpu.desc", isWidget: true, params: [] },
    { id: "ram", name: "plugin.system-media.action.ram.name", description: "plugin.system-media.action.ram.desc", isWidget: true, params: [] },
    { id: "volume", name: "plugin.system-media.action.volume.name", description: "plugin.system-media.action.volume.desc", isWidget: true, supportsEncoder: true, params: [] },
    { id: "now_playing", name: "plugin.system-media.action.now_playing.name", description: "plugin.system-media.action.now_playing.desc", isWidget: true, params: [] },
    { id: "play_pause", name: "plugin.system-media.action.play_pause.name", description: "plugin.system-media.action.play_pause.desc", params: [] },
    { id: "next", name: "plugin.system-media.action.next.name", description: "plugin.system-media.action.next.desc", params: [] },
    { id: "prev", name: "plugin.system-media.action.prev.name", description: "plugin.system-media.action.prev.desc", params: [] },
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
      const pct = await driver.memoryPercent();
      ctxRef.setTile({ deviceId: ev.deviceId, pageId: ev.pageId, keyId: ev.keyId, valueText: `${pct}%`, progress: pct / 100 });
    } else if (ev.actionId === "volume") {
      const v = await driver.getVolume();
      ctxRef.setTile({
        deviceId: ev.deviceId,
        pageId: ev.pageId,
        keyId: ev.keyId,
        valueText: v.muted ? ctxRef.t("plugin.system-media.tile.muted") : `${v.percent}%`,
        progress: v.muted ? 0 : v.percent / 100,
      });
    } else if (ev.actionId === "now_playing") {
      const title = await driver.nowPlaying();
      ctxRef.setTile({ deviceId: ev.deviceId, pageId: ev.pageId, keyId: ev.keyId, valueText: (title || ctxRef.t("plugin.system-media.tile.stopped")).slice(0, 31) });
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
