import { describe, expect, test } from "vitest";
import { PluginRuntime } from "../src/host.js";
import type { PluginToHostMessage } from "../src/sdk.js";
import { createClaudeCodePlugin } from "../../plugins/claude-code/index.js";
import { createGeminiPlugin } from "../../plugins/gemini/index.js";
import { accountsFromSettings, createMailPlugin } from "../../plugins/mail/index.js";
import { createSmartHomePlugin } from "../../plugins/smart-home/index.js";
import {
  busyPercent,
  createSystemMediaPlugin,
  playerScript,
  PLAYERS,
  RUNNING_PLAYERS_SCRIPT,
  usedMemoryPercent,
  dateText,
  busiestApp,
  gpuBusyPercent,
  networkTotals,
  swapUsed,
} from "../../plugins/system-media/index.js";
import { execFile } from "node:child_process";
import { mkdtemp, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { promisify } from "node:util";
import {
  computeWindowRect,
  createWindowManagementPlugin,
  parseScreens,
  SCREENS_SCRIPT,
  screenOf,
  type WindowCommand,
} from "../../plugins/window-management/index.js";

function harness() {
  const sent: PluginToHostMessage[] = [];
  const errors: string[] = [];
  const runtime = new PluginRuntime(
    (m) => sent.push(m),
    (id, level, msg) => {
      if (level === "error") errors.push(`${id}:${msg}`);
    },
  );
  return { runtime, sent, errors };
}

describe("PluginRuntime & fault isolation", () => {
  test("isolates plugin exceptions so one failing plugin never breaks others", async () => {
    const { runtime, sent, errors } = harness();
    runtime.register({
      manifest: { id: "bad", name: "Bad", version: "1", description: "", actions: [], settings: [] },
      onKeyDown() {
        throw new Error("boom");
      },
    });
    runtime.register({
      manifest: { id: "good", name: "Good", version: "1", description: "", actions: [], settings: [] },
      onKeyDown(ctx, ev) {
        ctx.setTile({ deviceId: ev.deviceId, pageId: ev.pageId, keyId: ev.keyId, valueText: "OK" });
      },
    });

    await runtime.handleMessage({ event: "registered", devices: [], settings: {} });
    await runtime.handleMessage({ event: "keyDown", deviceId: "dp-1", pageId: "p1", keyId: "k1", pluginId: "bad", actionId: "x", params: {} });
    await runtime.handleMessage({ event: "keyDown", deviceId: "dp-1", pageId: "p1", keyId: "k2", pluginId: "good", actionId: "y", params: {} });

    expect(errors).toEqual(["bad:boom"]);
    expect(sent).toEqual([{ event: "setTile", deviceId: "dp-1", pageId: "p1", keyId: "k2", valueText: "OK" }]);
  });
});

describe("Start order", () => {
  test("events that arrive while a plugin starts are delivered afterwards, and a hanging plugin holds up only itself", async () => {
    const { runtime } = harness();
    const seen: string[] = [];
    let release = () => {};
    const manifest = { name: "", version: "1", description: "", actions: [], settings: [] };
    runtime.register({ manifest: { id: "hangs", ...manifest }, onStart: () => new Promise(() => {}) });
    runtime.register({
      manifest: { id: "slow", ...manifest },
      onStart: () => new Promise((r) => (release = () => { seen.push("started"); r(); })),
      onWillAppear: () => void seen.push("appear"),
      onKeyDown: () => void seen.push("key"),
    });
    void runtime.handleMessage({ event: "registered", devices: [], settings: {} });
    const tile = { deviceId: "dp-1", pageId: "p1", keyId: "k1", pluginId: "slow", actionId: "x", params: {} };
    const appear = runtime.handleMessage({ event: "willAppear", ...tile });
    const key = runtime.handleMessage({ event: "keyDown", ...tile });
    release();
    await Promise.all([appear, key]);
    expect(seen).toEqual(["started", "appear", "key"]);
  });
});

describe("Claude Code plugin (D-062)", () => {
  test("PermissionRequest hook waits for Confirm/Cancel key on deck and reads AI Hub Bar limits", async () => {
    const { runtime, sent } = harness();
    const claude = createClaudeCodePlugin({
      hookPort: -1,
      approvals: { settleMs: 0 },
      readLimitsFile: async () => JSON.stringify({ claude: { usedPercent: 42 } }),
    });
    runtime.register(claude);
    await runtime.handleMessage({ event: "registered", devices: [], settings: {} });
    await runtime.handleMessage({ event: "willAppear", deviceId: "dp-1", pageId: "claude", keyId: "st", pluginId: "claude-code", actionId: "status", params: {} });
    await runtime.handleMessage({ event: "willAppear", deviceId: "dp-1", pageId: "claude", keyId: "lim", pluginId: "claude-code", actionId: "limits", params: {} });
    await runtime.handleMessage({ event: "willAppear", deviceId: "dp-1", pageId: "claude", keyId: "ok", pluginId: "claude-code", actionId: "confirm", params: {} });

    expect(sent.some((m) => m.event === "setTile" && m.keyId === "lim" && m.valueText === "42%" && m.progress === 0.42)).toBe(true);

    // PermissionRequest hook arrives -> tile shows "Approve Bash" -> user presses Confirm on deck
    const hookPromise = claude.submitHookEvent("permission", { tool_name: "Bash" });
    expect(sent.some((m) => m.event === "setTile" && m.keyId === "st" && m.valueText === "Approve Bash")).toBe(true);
    await runtime.handleMessage({ event: "keyDown", deviceId: "dp-1", pageId: "claude", keyId: "ok", pluginId: "claude-code", actionId: "confirm", params: {} });
    expect(await hookPromise).toMatchObject({ hookSpecificOutput: { hookEventName: "PermissionRequest", decision: { behavior: "allow" } } });

    // Second PermissionRequest hook -> user presses Cancel
    const denyPromise = claude.submitHookEvent("permission", { tool_name: "Edit" });
    await runtime.handleMessage({ event: "keyDown", deviceId: "dp-1", pageId: "claude", keyId: "no", pluginId: "claude-code", actionId: "cancel", params: {} });
    expect(await denyPromise).toMatchObject({
      hookSpecificOutput: { decision: { behavior: "deny", message: "Denied from DeckPult" } },
    });

    await runtime.stopAll();
  });
});

describe("Gemini plugin (D-063)", () => {
  test("reads CLI status and fires Quick AI Prompt", async () => {
    const { runtime, sent } = harness();
    const opened: Array<{ target: string; prompt: string }> = [];
    runtime.register(
      createGeminiPlugin({
        readStatusFile: async () => JSON.stringify({ status: "Active", usedPercent: 25 }),
        openTarget: async (target, prompt) => {
          opened.push({ target, prompt });
        },
      }),
    );
    await runtime.handleMessage({ event: "registered", devices: [], settings: {} });
    await runtime.handleMessage({ event: "willAppear", deviceId: "dp-1", pageId: "ai", keyId: "g1", pluginId: "gemini", actionId: "status", params: {} });
    expect(sent.some((m) => m.event === "setTile" && m.keyId === "g1" && m.valueText === "Active" && m.progress === 0.25)).toBe(true);

    await runtime.handleMessage({
      event: "keyDown",
      deviceId: "dp-1",
      pageId: "ai",
      keyId: "g2",
      pluginId: "gemini",
      actionId: "quick_prompt",
      params: { provider: "gemini", prompt: "Explain this diff" },
    });
    expect(opened).toEqual([{ target: "gemini", prompt: "Explain this diff" }]);
    await runtime.stopAll();
  });
});

describe("System & Media plugin", () => {
  test("pushes CPU/RAM/Volume/NowPlaying and handles volume encoder", async () => {
    const { runtime, sent } = harness();
    let vol = 40;
    let muted = false;
    const mediaCalls: string[] = [];
    runtime.register(
      createSystemMediaPlugin({
        cpuPercent: () => 33,
        memoryPercent: () => 67,
        getVolume: async () => ({ percent: vol, muted }),
        setVolume: async (p, m = false) => {
          vol = Math.max(0, Math.min(100, p));
          muted = m;
          return { percent: vol, muted };
        },
        nowPlaying: async () => "Interstellar",
        mediaControl: async (a) => {
          mediaCalls.push(a);
        },
      }),
    );
    await runtime.handleMessage({ event: "registered", devices: [], settings: {} });
    await runtime.handleMessage({ event: "willAppear", deviceId: "dp-1", pageId: "p1", keyId: "cpu", pluginId: "system-media", actionId: "cpu", params: {} });
    await runtime.handleMessage({ event: "willAppear", deviceId: "dp-1", pageId: "p1", keyId: "np", pluginId: "system-media", actionId: "now_playing", params: {} });
    await runtime.handleMessage({ event: "encoder", deviceId: "dp-1", pageId: "p1", keyId: "v", pluginId: "system-media", actionId: "volume", delta: 3, layer: 0, pressed: false, params: {} });
    await runtime.handleMessage({ event: "keyDown", deviceId: "dp-1", pageId: "p1", keyId: "nxt", pluginId: "system-media", actionId: "next", params: {} });

    expect(sent.some((m) => m.event === "setTile" && m.keyId === "cpu" && m.valueText === "33%")).toBe(true);
    expect(sent.some((m) => m.event === "setTile" && m.keyId === "np" && m.valueText === "Interstellar")).toBe(true);
    expect(sent.some((m) => m.event === "setTile" && m.keyId === "v" && m.valueText === "55%")).toBe(true);
    expect(mediaCalls).toEqual(["next"]);
    await runtime.stopAll();
  });
});

describe("System & Media: clock and microphone", () => {
  test("sends time and date once per change and switches the microphone", async () => {
    const { runtime, sent } = harness();
    let muted = false;
    let now = new Date(2026, 11, 23, 9, 5);
    runtime.register(
      createSystemMediaPlugin(
        {
          cpuPercent: () => 0,
          memoryPercent: () => 0,
          getVolume: async () => ({ percent: 0, muted: false }),
          setVolume: async (percent, m = false) => ({ percent, muted: m }),
          getMicMuted: async () => muted,
          setMicMuted: async (m) => {
            muted = m;
          },
          nowPlaying: async () => "",
          mediaControl: async () => {},
        },
        () => now,
      ),
    );
    const key = (keyId: string, actionId: string) => ({ deviceId: "dp-1", pageId: "p1", keyId, pluginId: "system-media", actionId, params: {} });
    await runtime.handleMessage({ event: "registered", devices: [], settings: {} });
    await runtime.handleMessage({ event: "willAppear", ...key("t", "clock") });
    await runtime.handleMessage({ event: "willAppear", ...key("mic", "mic_mute") });
    await runtime.handleMessage({ event: "keyDown", ...key("mic", "mic_mute") });
    const tiles = (id: string) => sent.filter((m) => m.event === "setTile" && m.keyId === id);
    expect(tiles("t")).toMatchObject([{ valueText: "09:05", label: "Wed 23 Dec" }]);
    expect(muted).toBe(true);
    expect(tiles("mic").map((m) => (m as { toggleState?: boolean }).toggleState)).toEqual([false, true]);
    await runtime.stopAll();
  });

  test("writes the date in the app's language", () => {
    const day = new Date(2026, 11, 23);
    expect(dateText(day, "de-DE")).toMatch(/^Mi\.? 23\. Dez/);
    expect(dateText(day, "uk-UA")).toContain("23");
  });
});

describe("System & Media: figures of the computer", () => {
  test("fills the tiles of a statistics page and reads each figure once per round", async () => {
    const { runtime, sent } = harness();
    let now = new Date(2026, 11, 23, 9, 5).getTime();
    let cpuReads = 0;
    let bytes = 0;
    runtime.register(
      createSystemMediaPlugin(
        {
          cpuPercent: () => (cpuReads++, 21),
          memoryPercent: () => 50,
          getVolume: async () => ({ percent: 0, muted: false }),
          setVolume: async (percent, m = false) => ({ percent, muted: m }),
          disk: async () => ({ free: 87.4e9, total: 245e9 }),
          gpuPercent: async () => 16,
          networkBytes: async () => ({ received: (bytes += 5e6), sent: bytes / 10 }),
          uptimeSeconds: () => 3 * 86400 + 4 * 3600 + 59,
          topApp: async () => ({ name: "Xcode", percent: 180 }),
          nowPlaying: async () => "",
          mediaControl: async () => {},
        },
        () => new Date((now += 1000)),
      ),
    );
    await runtime.handleMessage({ event: "registered", devices: [], settings: {} });
    for (const [keyId, actionId] of [["a", "cpu"], ["b", "cpu"], ["d", "disk"], ["dd", "disk_detail"], ["g", "gpu"], ["n", "net_down"], ["u", "uptime"], ["t", "top_app"], ["c", "calendar"]] as const)
      await runtime.handleMessage({ event: "willAppear", deviceId: "dp-1", pageId: "p1", keyId, pluginId: "system-media", actionId, params: {} });
    const tile = (id: string) => sent.filter((m) => m.event === "setTile" && m.keyId === id);
    expect(cpuReads).toBe(1);
    expect(tile("b")).toMatchObject([{ valueText: "21%", progress: 0.21 }]);
    expect(tile("d")).toMatchObject([{ valueText: "64%", label: "87 GB free" }]);
    expect(tile("dd")).toMatchObject([{ valueText: "87 GB free", label: "of 245 GB" }]);
    expect(tile("g")).toMatchObject([{ valueText: "16%" }]);
    expect(tile("n")).toMatchObject([{ valueText: "0.0" }]);
    expect(tile("u")).toMatchObject([{ valueText: "3d 4h" }]);
    expect(tile("t")).toMatchObject([{ valueText: "180%", label: "Xcode" }]);
    expect(tile("c")).toMatchObject([{ valueText: "month:2026-12-23/0" }]);
    await runtime.stopAll();
  });

  test("reads what the Mac's commands print", () => {
    expect(gpuBusyPercent('"PerformanceStatistics" = {"Device Utilization %"=16,"Renderer Utilization %"=9}')).toBe(16);
    expect(gpuBusyPercent("")).toBeNull();
    expect(swapUsed("total = 3072.00M  used = 2048.00M  free = 1024.00M  (encrypted)")).toBe(2 ** 31);
    const netstat = [
      "Name       Mtu   Network       Address            Ipkts Ierrs     Ibytes    Opkts Oerrs     Obytes  Coll",
      "lo0        16384 <Link#1>                       4307976     0 3500045578  4307976     0 3500045578     0",
      "en1        1500  <Link#13>   1c:f6:4c:00:00:01      100     0       5000       50     0        700     0",
      "en1        1500  192.168.1     192.168.1.2          100     -       5000       50     -        700     -",
      "utun4      1380  <Link#20>                           90     0       4000       40     0        600     0",
    ].join("\n");
    expect(networkTotals(netstat)).toEqual({ received: 5000, sent: 700 });
    expect(busiestApp(" %CPU COMM\n 25,6 Claude Helper (Renderer)\n 3.0 x")).toEqual({ name: "Claude", percent: 26 });
    expect(busiestApp("")).toBeNull();
  });
});

describe("System & Media readings", () => {
  test("CPU is the busy share of time between two readings, not the load average", () => {
    expect(busyPercent({ idle: 1000, total: 2000 }, { idle: 1300, total: 3000 })).toBe(70);
    expect(busyPercent({ idle: 5, total: 10 }, { idle: 5, total: 10 })).toBe(0);
  });

  // Taken from a Mac mini with 16 GB: Node's freemem() said 99 % used, Activity Monitor about three quarters.
  const vmStat = [
    "Mach Virtual Memory Statistics: (page size of 16384 bytes)",
    "Pages free:                                    13084.",
    "Pages active:                                 242306.",
    "Pages inactive:                               235903.",
    "Pages wired down:                             209002.",
    "Pages purgeable:                                7441.",
    "File-backed pages:                            188171.",
    "Anonymous pages:                              279367.",
    "Pages occupied by compressor:                 297985.",
  ].join("\n");

  test("RAM counts app memory, wired and compressed, as Activity Monitor does", () => {
    expect(usedMemoryPercent(vmStat, 17179869184)).toBe(74);
    expect(usedMemoryPercent("nothing useful", 17179869184)).toBeNull();
    // Older macOS without "Anonymous pages": active pages instead.
    expect(usedMemoryPercent(vmStat.replace(/^Anonymous.*$/m, ""), 17179869184)).toBe(percentOf(242306 + 209002 + 297985));
    function percentOf(pages: number) {
      return Math.round((pages * 16384 * 100) / 17179869184);
    }
  });

  test("each player gets a script of its own, so a missing Spotify does not break Music", () => {
    for (const what of ["title", "play_pause", "next", "prev"] as const) {
      expect(playerScript("Music", what)).not.toContain("Spotify");
    }
    expect(PLAYERS).toEqual(["Spotify", "Music"]);
  });

  // Compiles only, runs nothing: running a "tell" would start Music.
  test.skipIf(process.platform !== "darwin")("the scripts compile on this Mac (Music ships with macOS)", async () => {
    const folder = await mkdtemp(join(tmpdir(), "deckpult-osa-"));
    try {
      const compile = async (script: string) => {
        await writeFile(join(folder, "s.applescript"), script);
        await promisify(execFile)("/usr/bin/osacompile", ["-o", join(folder, "s.scpt"), join(folder, "s.applescript")]);
      };
      await compile(RUNNING_PLAYERS_SCRIPT);
      for (const what of ["title", "play_pause", "next", "prev"] as const) await compile(playerScript("Music", what));
    } finally {
      await rm(folder, { recursive: true, force: true });
    }
  });
});

describe("Window Management plugin (D-065)", () => {
  test("computes halves/thirds/maximize geometry and dispatches commands", async () => {
    const screen = { x: 0, y: 25, width: 1500, height: 900 };
    expect(computeWindowRect(screen, "left_half")).toEqual({ x: 0, y: 25, width: 750, height: 900 });
    expect(computeWindowRect(screen, "right_half")).toEqual({ x: 750, y: 25, width: 750, height: 900 });
    expect(computeWindowRect(screen, "center_third")).toEqual({ x: 500, y: 25, width: 500, height: 900 });
    expect(computeWindowRect(screen, "maximize")).toEqual(screen);

    const { runtime } = harness();
    const ran: WindowCommand[] = [];
    runtime.register(createWindowManagementPlugin({ apply: async (c) => { ran.push(c); } }));
    await runtime.handleMessage({ event: "registered", devices: [], settings: {} });
    await runtime.handleMessage({ event: "keyDown", deviceId: "dp-1", pageId: "w", keyId: "k1", pluginId: "window-management", actionId: "left_half", params: {} });
    await runtime.handleMessage({ event: "keyDown", deviceId: "dp-1", pageId: "w", keyId: "k2", pluginId: "window-management", actionId: "next_display", params: {} });
    expect(ran).toEqual(["left_half", "next_display"]);
  });
});

describe("Mail IMAP plugin (D-064)", () => {
  test("aggregates unread counts across multiple accounts and opens mail client", async () => {
    const { runtime, sent } = harness();
    let openedApp = "";
    runtime.register(
      createMailPlugin({
        fetchSummary: async (acc) =>
          acc.id === "default"
            ? { unread: 3, total: 10, lastFrom: "Alice", lastSubject: "Build ready" }
            : { unread: 2, total: 5, lastFrom: "Bob", lastSubject: "Invoice" },
        openMailClient: async (app) => {
          openedApp = app ?? "default";
        },
      }),
    );
    const settings = {
      host: "imap.example.com",
      port: 993,
      user: "me@example.com",
      password: "secret",
      extraAccountsJson: JSON.stringify([{ id: "work", host: "imap.work.com", port: 993, user: "w@work.com", password: "pw" }]),
    };
    expect(accountsFromSettings(settings)).toHaveLength(2);
    await runtime.handleMessage({ event: "registered", devices: [], settings: { mail: settings } });
    await runtime.handleMessage({ event: "willAppear", deviceId: "dp-1", pageId: "m", keyId: "in", pluginId: "mail", actionId: "inbox", params: {} });
    expect(sent.some((m) => m.event === "setTile" && m.keyId === "in" && m.valueText === "5 new" && m.label === "Build ready")).toBe(true);

    await runtime.handleMessage({ event: "keyDown", deviceId: "dp-1", pageId: "m", keyId: "in", pluginId: "mail", actionId: "inbox", params: { app: "Spark" } });
    expect(openedApp).toBe("Spark");
    await runtime.stopAll();
  });
});

describe("Smart Home plugin (D-066, D-067)", () => {
  test("Home Assistant toggle/dimmer works", async () => {
    const { runtime, sent } = harness();
    const haCalls: string[] = [];
    let haOn = false;
    runtime.register(
      createSmartHomePlugin({
        haFetch: async (_url, _tok, path, method, body) => {
          haCalls.push(`${method} ${path}`);
          if (method === "POST" && path.includes("/toggle")) haOn = !haOn;
          if (method === "POST" && path.includes("/turn_on") && body) haOn = true;
          return { state: haOn ? "on" : "off", attributes: { brightness: haOn ? 204 : 0 } };
        },
      }),
    );

    await runtime.handleMessage({
      event: "registered",
      devices: [],
      settings: {
        "smart-home": {
          haUrl: "http://ha.local:8123",
          haToken: "tok",
        },
      },
    });

    // HA toggle + encoder dim
    await runtime.handleMessage({ event: "keyDown", deviceId: "dp-1", pageId: "sh", keyId: "l1", pluginId: "smart-home", actionId: "ha_toggle", params: { entityId: "light.desk" } });
    expect(haCalls).toContain("POST /api/services/light/toggle");
    expect(sent.some((m) => m.event === "setTile" && m.keyId === "l1" && m.toggleState === true && m.valueText === "80%")).toBe(true);

    await runtime.handleMessage({ event: "encoder", deviceId: "dp-1", pageId: "sh", keyId: "l1", pluginId: "smart-home", actionId: "ha_toggle", delta: -4, layer: 0, pressed: false, params: { entityId: "light.desk" } });
    expect(sent.some((m) => m.event === "setTile" && m.keyId === "l1" && m.valueText === "60%")).toBe(true);

    // Only an entity id gets into the address of a request.
    const calls = haCalls.length;
    for (const actionId of ["ha_toggle", "ha_scene"])
      for (const entityId of ["homeassistant/restart?x.y", "../config.x", "light", "light.a.b"])
        await runtime.handleMessage({ event: "keyDown", deviceId: "dp-1", pageId: "sh", keyId: "l2", pluginId: "smart-home", actionId, params: { entityId } });
    expect(haCalls).toHaveLength(calls);

    await runtime.stopAll();
  });
});

describe("Window Management screens (macOS)", () => {
  // A 2560 × 1080 screen with the Dock on the left and a 30-point menu bar, a second screen to its right.
  const text = JSON.stringify({
    screens: [{ x: 67, y: 30, width: 2493, height: 1050 }, { x: 2560, y: 0, width: 1920.4, height: 1080 }],
    window: { x: 2700, y: 0 },
  });

  test("halves stay beside the Dock and below the menu bar", () => {
    const { screens } = parseScreens(text);
    expect(computeWindowRect(screens[0]!, "left_half")).toEqual({ x: 67, y: 30, width: 1246, height: 1050 });
  });

  test("the window's own screen is used, else the main one", () => {
    const { screens, window } = parseScreens(text);
    expect(screens[1]!.width).toBe(1920);
    expect(screenOf(screens, window)).toBe(1);
    expect(screenOf(screens, null)).toBe(0);
    expect(screenOf(screens, { x: -5000, y: 0 })).toBe(0);
  });

  test("bad output gives no screens, so nothing is moved", () => {
    expect(parseScreens("not json").screens).toEqual([]);
    expect(parseScreens(JSON.stringify({ screens: [{ x: 0, y: 0, width: 0, height: 10 }] })).screens).toEqual([]);
  });

  // Reads only: the screens, and the front window's position if this process may ask System Events.
  test.skipIf(process.platform !== "darwin")("the screens script runs on this Mac", async () => {
    const { stdout } = await promisify(execFile)("/usr/bin/osascript", ["-l", "JavaScript", "-e", SCREENS_SCRIPT]);
    expect(parseScreens(stdout).screens.length).toBeGreaterThan(0);
  });
});
