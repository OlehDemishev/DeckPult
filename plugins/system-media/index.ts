// System & Media plugin: figures of the computer, clock, calendar, volume, now playing + playback controls.
import { execFile } from "node:child_process";
import { statfs } from "node:fs/promises";
import { cpus, freemem, totalmem, uptime } from "node:os";
import { promisify } from "node:util";
import type { DeckPultPlugin, KeyActionEvent, PluginContext, PluginManifest } from "../../plugin-host/src/sdk.js";
import { powershell, windowsDriver } from "./windows.js";

const execFileAsync = promisify(execFile);

export interface SystemMediaDriver {
  cpuPercent(): number;
  memoryPercent(): number | Promise<number>;
  getVolume(): Promise<{ percent: number; muted: boolean }>;
  setVolume(percent: number, muted?: boolean): Promise<{ percent: number; muted: boolean }>;
  /** Whether the microphone is off; null where the computer cannot say. */
  getMicMuted?(): Promise<boolean | null>;
  setMicMuted?(muted: boolean): Promise<void>;
  /** Memory moved out to the disk. */
  swapBytes?(): Promise<number | null>;
  /** Bytes of the startup disk. */
  disk?(): Promise<{ free: number; total: number }>;
  gpuPercent?(): Promise<number | null>;
  /** Bytes since the computer started, over all networks. */
  networkBytes?(): Promise<{ received: number; sent: number } | null>;
  uptimeSeconds?(): number;
  /** The program with the most processor time; 100 percent is one core, as in Activity Monitor. */
  topApp?(): Promise<{ name: string; percent: number } | null>;
  nowPlaying(): Promise<string>;
  mediaControl(action: "play_pause" | "next" | "prev"): Promise<void>;
}

type TileContent = { valueText?: string; label?: string; progress?: number; toggleState?: boolean };

const two = (n: number) => String(n).padStart(2, "0");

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

/** `sysctl -n vm.swapusage`, in bytes. */
export function swapUsed(sysctl: string): number | null {
  const m = /used = (\d+(?:[.,]\d+)?)M/.exec(sysctl);
  return m ? Number(m[1]!.replace(",", ".")) * 2 ** 20 : null;
}

/** `ioreg -r -d 1 -c IOAccelerator`: the busiest graphics processor. */
export function gpuBusyPercent(ioreg: string): number | null {
  const all = [...ioreg.matchAll(/"Device Utilization %"=(\d+)/g)].map((m) => Number(m[1]));
  return all.length ? Math.min(100, Math.max(...all)) : null;
}

/** `netstat -ibn`: one line per network card (`<Link#…>`), without the computer's talk to itself and without tunnels, whose data runs over a card too. */
export function networkTotals(netstat: string): { received: number; sent: number } {
  const seen = new Set<string>();
  let received = 0;
  let sent = 0;
  for (const line of netstat.split("\n")) {
    const cols = line.trim().split(/\s+/);
    const name = cols[0] ?? "";
    if (!/^en\d/.test(name) || !cols[2]?.startsWith("<Link#") || seen.has(name)) continue;
    seen.add(name);
    // From the right: a card without an address has one column less.
    received += Number(cols.at(-5)) || 0;
    sent += Number(cols.at(-2)) || 0;
  }
  return { received, sent };
}

/** `ps -Aceo pcpu,comm -r`: a helper process counts under its program's name. */
export function busiestApp(ps: string): { name: string; percent: number } | null {
  const m = /^\s*(\d+(?:[.,]\d+)?)\s+(.+?)\s*$/m.exec(ps);
  if (!m) return null;
  const name = m[2]!.replace(/ Helper\b.*$/, "");
  return { name: [...name].slice(0, 20).join(""), percent: Math.round(Number(m[1]!.replace(",", "."))) };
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

/** What the microphone goes back to. macOS has no "input muted", only the level. */
let micLevel = 75;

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
  async getMicMuted() {
    if (process.platform !== "darwin") return null;
    // An input without a level of its own reports "missing value".
    const level = /input volume:(\d+)/i.exec((await osascript("get volume settings")).stdout);
    return level ? Number(level[1]) === 0 : null;
  },
  async setMicMuted(muted) {
    if (process.platform !== "darwin") return;
    if (muted) {
      const level = Number(/input volume:(\d+)/i.exec((await osascript("get volume settings")).stdout)?.[1] ?? 0);
      if (level > 0) micLevel = level;
    }
    await osascript(`set volume input volume ${muted ? 0 : micLevel}`);
  },
  async swapBytes() {
    if (process.platform !== "darwin") return null;
    return swapUsed((await execFileAsync("/usr/sbin/sysctl", ["-n", "vm.swapusage"])).stdout);
  },
  async disk() {
    const fs = await statfs("/");
    return { free: fs.bavail * fs.bsize, total: fs.blocks * fs.bsize };
  },
  async gpuPercent() {
    if (process.platform !== "darwin") return null;
    return gpuBusyPercent((await execFileAsync("/usr/sbin/ioreg", ["-r", "-d", "1", "-c", "IOAccelerator"], { maxBuffer: 8 << 20 })).stdout);
  },
  async networkBytes() {
    if (process.platform !== "darwin") return null;
    return networkTotals((await execFileAsync("/usr/sbin/netstat", ["-ibn"], { maxBuffer: 8 << 20 })).stdout);
  },
  uptimeSeconds: () => uptime(),
  async topApp() {
    if (process.platform !== "darwin") return null;
    return busiestApp((await execFileAsync("/bin/ps", ["-Aceo", "pcpu,comm", "-r"], { maxBuffer: 8 << 20 })).stdout);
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

/** "Wed 23 Dec", in the order and words of the language. */
export function dateText(date: Date, locale: string): string {
  return new Intl.DateTimeFormat(locale, { weekday: "short", day: "numeric", month: "short" }).format(date).replaceAll(",", "");
}

export const SYSTEM_MEDIA_MANIFEST: PluginManifest = {
  id: "system-media",
  name: "plugin.system-media.name",
  version: "0.7.0",
  description: "plugin.system-media.desc",
  actions: [
    { id: "cpu", name: "plugin.system-media.action.cpu.name", description: "plugin.system-media.action.cpu.desc", isWidget: true, params: [] },
    { id: "ram", name: "plugin.system-media.action.ram.name", description: "plugin.system-media.action.ram.desc", isWidget: true, params: [] },
    { id: "disk", name: "plugin.system-media.action.disk.name", description: "plugin.system-media.action.disk.desc", isWidget: true, params: [] },
    { id: "gpu", name: "plugin.system-media.action.gpu.name", description: "plugin.system-media.action.gpu.desc", isWidget: true, params: [] },
    { id: "ram_detail", name: "plugin.system-media.action.ram_detail.name", description: "plugin.system-media.action.ram_detail.desc", isWidget: true, params: [] },
    { id: "swap", name: "plugin.system-media.action.swap.name", description: "plugin.system-media.action.swap.desc", isWidget: true, params: [] },
    { id: "disk_detail", name: "plugin.system-media.action.disk_detail.name", description: "plugin.system-media.action.disk_detail.desc", isWidget: true, params: [] },
    { id: "net_down", name: "plugin.system-media.action.net_down.name", description: "plugin.system-media.action.net_down.desc", isWidget: true, params: [] },
    { id: "net_up", name: "plugin.system-media.action.net_up.name", description: "plugin.system-media.action.net_up.desc", isWidget: true, params: [] },
    { id: "uptime", name: "plugin.system-media.action.uptime.name", description: "plugin.system-media.action.uptime.desc", isWidget: true, params: [] },
    { id: "top_app", name: "plugin.system-media.action.top_app.name", description: "plugin.system-media.action.top_app.desc", isWidget: true, params: [] },
    { id: "volume", name: "plugin.system-media.action.volume.name", description: "plugin.system-media.action.volume.desc", isWidget: true, supportsEncoder: true, params: [] },
    { id: "mic_mute", name: "plugin.system-media.action.mic_mute.name", description: "plugin.system-media.action.mic_mute.desc", params: [] },
    { id: "clock", name: "plugin.system-media.action.clock.name", description: "plugin.system-media.action.clock.desc", isWidget: true, params: [] },
    { id: "calendar", name: "plugin.system-media.action.calendar.name", description: "plugin.system-media.action.calendar.desc", isWidget: true, params: [] },
    { id: "now_playing", name: "plugin.system-media.action.now_playing.name", description: "plugin.system-media.action.now_playing.desc", isWidget: true, params: [] },
    { id: "play_pause", name: "plugin.system-media.action.play_pause.name", description: "plugin.system-media.action.play_pause.desc", params: [] },
    { id: "next", name: "plugin.system-media.action.next.name", description: "plugin.system-media.action.next.desc", params: [] },
    { id: "prev", name: "plugin.system-media.action.prev.name", description: "plugin.system-media.action.prev.desc", params: [] },
  ],
  settings: [],
};

/** On Windows the helper starts with the first thing it is asked. */
function platformDriver(): SystemMediaDriver {
  return process.platform === "win32" ? { ...defaultDriver, ...windowsDriver(powershell()) } : defaultDriver;
}

export function createSystemMediaPlugin(driver: SystemMediaDriver = platformDriver(), clockNow: () => Date = () => new Date()): DeckPultPlugin {
  const watched = new Map<string, KeyActionEvent>();
  let ctxRef: PluginContext | null = null;
  let timer: ReturnType<typeof setInterval> | undefined;
  const shown = new Map<string, string>();
  const failed = new Set<string>(); // actions whose failure is in the log
  const keyOf = (ev: KeyActionEvent) => `${ev.deviceId}/${ev.pageId}/${ev.keyId}`;

  /** Sends only what differs from the last time. */
  function showChange(ev: KeyActionEvent, what: TileContent) {
    const text = JSON.stringify(what);
    if (shown.get(keyOf(ev)) === text) return;
    shown.set(keyOf(ev), text);
    ctxRef?.setTile({ deviceId: ev.deviceId, pageId: ev.pageId, keyId: ev.keyId, ...what });
  }

  /** Several tiles can show one figure: it is read once per round, or the second reading of the processor would span no time. */
  const round = new Map<string, unknown>();
  function once<T>(what: string, read: () => T): T {
    if (!round.has(what)) round.set(what, read());
    return round.get(what) as T;
  }

  const percent = (pct: number) => ({ valueText: `${pct}%`, progress: pct / 100 });

  /** What a tile shows now; null leaves it as it is. */
  async function content(actionId: string, t: PluginContext["t"]): Promise<TileContent | null> {
    switch (actionId) {
      case "cpu":
        return percent(once("cpu", () => driver.cpuPercent()));
      case "ram":
        return percent(await once("ram", async () => driver.memoryPercent()));
      case "ram_detail": {
        const pct = await once("ram", async () => driver.memoryPercent());
        const total = totalmem() / 2 ** 30;
        return { valueText: t("plugin.system-media.tile.gb_of", { used: ((total * pct) / 100).toFixed(1), total: Math.round(total) }), label: t("plugin.system-media.tile.memory_used") };
      }
      case "swap": {
        const bytes = await once("swap", async () => driver.swapBytes?.());
        return typeof bytes === "number" ? { valueText: (bytes / 2 ** 30).toFixed(1), label: t("plugin.system-media.tile.swap") } : null;
      }
      case "disk":
      case "disk_detail": {
        const disk = await once("disk", async () => driver.disk?.());
        if (!disk || disk.total <= 0) return null;
        const gb = (bytes: number) => Math.round(bytes / 1e9);
        if (actionId === "disk_detail") return { valueText: t("plugin.system-media.tile.disk_free", { gb: gb(disk.free) }), label: t("plugin.system-media.tile.disk_of", { total: gb(disk.total) }) };
        return { ...percent(Math.round((1 - disk.free / disk.total) * 100)), label: t("plugin.system-media.tile.disk_free", { gb: gb(disk.free) }) };
      }
      case "gpu": {
        const pct = await once("gpu", async () => driver.gpuPercent?.());
        return typeof pct === "number" ? percent(pct) : null;
      }
      case "net_down":
      case "net_up": {
        const speed = await once("net", networkSpeed);
        if (!speed) return null;
        const mb = (actionId === "net_down" ? speed.received : speed.sent) / 1e6;
        return { valueText: mb >= 10 ? String(Math.round(mb)) : mb.toFixed(1), label: t(actionId === "net_down" ? "plugin.system-media.tile.down" : "plugin.system-media.tile.up") };
      }
      case "uptime": {
        const minutes = Math.floor(once("uptime", () => driver.uptimeSeconds?.() ?? 0) / 60);
        const h = Math.floor(minutes / 60);
        return { valueText: h >= 24 ? t("plugin.system-media.tile.days", { d: Math.floor(h / 24), h: h % 24 }) : t("plugin.system-media.tile.hours", { h, m: minutes % 60 }), label: t("plugin.system-media.tile.uptime") };
      }
      case "top_app": {
        const app = await once("top", async () => driver.topApp?.());
        return app ? { valueText: `${app.percent}%`, label: app.name } : null;
      }
      case "volume": {
        const v = await once("volume", () => driver.getVolume());
        return { valueText: v.muted ? t("plugin.system-media.tile.muted") : `${v.percent}%`, progress: v.muted ? 0 : v.percent / 100 };
      }
      case "mic_mute": {
        const muted = await driver.getMicMuted?.();
        return typeof muted === "boolean" ? { toggleState: muted } : null;
      }
      case "clock": {
        const now = clockNow();
        return { valueText: `${two(now.getHours())}:${two(now.getMinutes())}`, label: dateText(now, t("plugin.system-media.tile.locale")) };
      }
      case "calendar": {
        const now = clockNow();  // the deck draws the month itself (D-057); weeks start on Monday
        return { valueText: `month:${now.getFullYear()}-${two(now.getMonth() + 1)}-${two(now.getDate())}/0` };
      }
      case "now_playing": {
        const title = await once("title", () => driver.nowPlaying());
        return { valueText: (title || t("plugin.system-media.tile.stopped")).slice(0, 31) };
      }
      default:
        return null;
    }
  }

  let lastNet: { received: number; sent: number; at: number } | null = null;
  async function networkSpeed(): Promise<{ received: number; sent: number } | null> {
    const bytes = await driver.networkBytes?.();
    if (!bytes) return null;
    const now = { ...bytes, at: clockNow().getTime() };
    const before = lastNet;
    lastNet = now;
    const seconds = before ? (now.at - before.at) / 1000 : 0;
    if (!before || seconds <= 0) return { received: 0, sent: 0 };
    // An interface that went away takes its count with it.
    return { received: Math.max(0, now.received - before.received) / seconds, sent: Math.max(0, now.sent - before.sent) / seconds };
  }

  async function updateTile(ev: KeyActionEvent) {
    if (!ctxRef) return;
    try {
      const what = await content(ev.actionId, ctxRef.t);
      if (what) showChange(ev, what);
    } catch (e) {
      const text = `${ev.actionId}: ${e instanceof Error ? e.message : String(e)}`;
      if (!failed.has(ev.actionId)) ctxRef.log("warn", text);
      failed.add(ev.actionId);
    }
  }

  return {
    manifest: SYSTEM_MEDIA_MANIFEST,
    onStart(ctx) {
      ctxRef = ctx;
      timer = setInterval(() => {
        round.clear();
        for (const ev of watched.values()) void updateTile(ev);
      }, 3000);
    },
    onStop() {
      clearInterval(timer);
    },
    async onWillAppear(_ctx, ev) {
      watched.set(keyOf(ev), ev);
      shown.delete(keyOf(ev));
      await updateTile(ev);
    },
    onWillDisappear(_ctx, ev) {
      watched.delete(keyOf(ev));
    },
    async onKeyDown(_ctx, ev) {
      if (ev.actionId === "volume") {
        const cur = await driver.getVolume();
        await driver.setVolume(cur.percent, !cur.muted);
        round.delete("volume");
        await updateTile(ev);
      } else if (ev.actionId === "mic_mute") {
        const muted = await driver.getMicMuted?.();
        if (typeof muted !== "boolean") return;
        await driver.setMicMuted?.(!muted);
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
      round.delete("volume");
      await updateTile(ev);
    },
  };
}
