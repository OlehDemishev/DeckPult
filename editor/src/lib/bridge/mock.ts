// A pretend app for the plain browser: three decks (one per Tier 1 board) in different states, the sync rules of
// docs/EDITOR.md in small, and controls to make things happen (connect, a change on the deck, a failing send).
// It speaks the bridge's JSON text, so the editor runs exactly the code it runs in the real apps.
import type { Lamp } from "../host/lamps";
import { commandHash } from "../host/sha256";
import { cloneJson } from "../model/doc";
import type { LayoutDoc } from "../model/types";
import { decodeIcon, encodeIcon, fromBase64, iconIdOf, toBase64 } from "../icons/dpi";
import { pickLocale } from "../i18n";
import type { Transport } from "./client";
import { deskLayout, deskOnDeck, roundLayout, studioLayout } from "./mock-data";
import type { Device, Events, HostActionsConfig, InstalledAppInfo, LinkKind, LiveTile, PluginField, PluginManifest, Sync, SyncError } from "./types";

interface MockDeck {
  device: Device;
  doc: LayoutDoc | null;
  /** What the deck holds. */
  onDeck: LayoutDoc | null;
  syncedRevision: number;
  edited: boolean;
  sendRequested: boolean;
  failNext: SyncError | null;
  lastLink: LinkKind;
}

const sync = (state: Sync["state"], progress: number | null = null, error: Sync["error"] = null): Sync => ({ state, progress, error });

function sampleIcon(): Uint8Array {
  // A 48 px "camera" made of a few colours: a rounded body, a lens and a flash.
  const n = 48;
  const palette: Array<[number, number, number, number]> = [
    [0, 0, 0, 0],
    [255, 255, 255, 255],
    [255, 255, 255, 140],
    [255, 196, 61, 255],
    [30, 41, 59, 255],
  ];
  const px = new Uint8Array(n * n);
  for (let y = 0; y < n; y++)
    for (let x = 0; x < n; x++) {
      let p = 0;
      const inBody = x >= 4 && x < 44 && y >= 12 && y < 40 && !(Math.min(x - 4, 43 - x) < 3 && Math.min(y - 12, 39 - y) < 3);
      if (inBody) p = 1;
      if (x >= 16 && x < 30 && y >= 8 && y < 13) p = 1;
      const d = Math.hypot(x - 24, y - 26);
      if (d < 10) p = 4;
      if (d < 7) p = 2;
      if (d < 4) p = 1;
      if (x >= 36 && x < 41 && y >= 15 && y < 19) p = 3;
      px[y * n + x] = p;
    }
  return encodeIcon({ width: n, height: n, palette, pixels: px });
}

const LAMP_PARAM: PluginField = { key: "deviceId", label: "plugin.smart-home.param.lamp", type: "select", required: true, optionsFrom: "lights", options: [{ value: "last", label: "plugin.smart-home.param.last" }] };
const MOCK_LAMPS: Lamp[] = [
  { value: "bf01", label: "Desk", source: "tuya", ip: "192.168.1.41", version: "3.4", state: "online", can: { dim: true, white: true, colour: true } },
  { value: "bf02", label: "Tuya …c81f", source: "tuya", ip: "192.168.1.52", version: "3.5", state: "no_key", can: { dim: false, white: false, colour: false } },
  { value: "matter:1/1", label: "Shelf", source: "matter", state: "offline", can: { dim: true, white: true, colour: false } },
];

export class MockApp implements Transport {
  readonly kind = "mock" as const;
  private listener: (m: unknown) => void = () => {};
  readonly decks: MockDeck[] = [];
  readonly icons = new Map<string, Uint8Array>();
  readonly tileValues = new Map<string, LiveTile[]>();
  readonly hostActions = new Map<string, HostActionsConfig>();
  readonly approvedHashes = new Set<string>();
  readonly approvedApps = new Set<string>();
  readonly installedApps: InstalledAppInfo[] = [
    { name: "Claude", bundleId: "com.anthropic.claudefordesktop", path: "/Applications/Claude.app" },
    { name: "Visual Studio Code", bundleId: "com.microsoft.VSCode", path: "/Applications/Visual Studio Code.app" },
    { name: "OBS", bundleId: "com.obsproject.obs-studio", path: "/Applications/OBS.app" },
    { name: "Safari", bundleId: "com.apple.Safari", path: "/Applications/Safari.app" },
    { name: "Terminal", bundleId: "com.apple.Terminal", path: "/System/Applications/Utilities/Terminal.app" },
    { name: "Slack", bundleId: "com.tinyspeck.slackmacgap", path: "/Applications/Slack.app" },
  ];
  readonly pluginSettings = new Map<string, Record<string, unknown>>([["smart-home", { lights: JSON.stringify(MOCK_LAMPS) }]]);
  readonly mockPlugins: PluginManifest[] = [
    {
      id: "claude-code",
      name: "plugin.claude-code.name",
      version: "0.5.0",
      description: "plugin.claude-code.desc",
      actions: [
        { id: "status", name: "plugin.claude-code.action.status.name", description: "plugin.claude-code.action.status.desc", isWidget: true, params: [] },
        { id: "confirm", name: "plugin.claude-code.action.confirm.name", description: "plugin.claude-code.action.confirm.desc", params: [] },
        { id: "cancel", name: "plugin.claude-code.action.cancel.name", description: "plugin.claude-code.action.cancel.desc", params: [] },
        { id: "stop", name: "plugin.claude-code.action.stop.name", description: "plugin.claude-code.action.stop.desc", params: [] },
        { id: "limits", name: "plugin.claude-code.action.limits.name", description: "plugin.claude-code.action.limits.desc", isWidget: true, params: [] },
      ],
      settings: [{ key: "hookPort", label: "plugin.claude-code.setting.hookPort.label", type: "number", defaultValue: 47832 }],
    },
    {
      id: "window-management",
      name: "plugin.window-management.name",
      version: "0.5.0",
      description: "plugin.window-management.desc",
      actions: [
        { id: "left_half", name: "plugin.window-management.action.left_half.name", description: "plugin.window-management.action.left_half.desc", params: [] },
        { id: "right_half", name: "plugin.window-management.action.right_half.name", description: "plugin.window-management.action.right_half.desc", params: [] },
        { id: "maximize", name: "plugin.window-management.action.maximize.name", description: "plugin.window-management.action.maximize.desc", params: [] },
        { id: "next_display", name: "plugin.window-management.action.next_display.name", description: "plugin.window-management.action.next_display.desc", params: [] },
      ],
      settings: [],
    },
    {
      id: "smart-home",
      name: "plugin.smart-home.name",
      version: "0.7.0",
      description: "plugin.smart-home.desc",
      actions: [
        { id: "ha_toggle", name: "plugin.smart-home.action.ha_toggle.name", description: "plugin.smart-home.action.ha_toggle.desc", isWidget: true, supportsEncoder: true, params: [{ key: "entityId", label: "plugin.smart-home.action.ha_toggle.param.entityId.label", type: "text", required: true, placeholder: "plugin.smart-home.action.ha_toggle.param.entityId.placeholder" }] },
        { id: "lamp_toggle", name: "plugin.smart-home.action.lamp_toggle.name", description: "plugin.smart-home.action.lamp_toggle.desc", isWidget: true, supportsEncoder: true, params: [LAMP_PARAM] },
        { id: "lamp_brightness", name: "plugin.smart-home.action.lamp_brightness.name", description: "plugin.smart-home.action.lamp_brightness.desc", isWidget: true, supportsEncoder: true, params: [LAMP_PARAM, { key: "percent", label: "plugin.smart-home.param.brightness", type: "number", defaultValue: 50, keyOnly: true }] },
        { id: "lamp_white", name: "plugin.smart-home.action.lamp_white.name", description: "plugin.smart-home.action.lamp_white.desc", isWidget: true, supportsEncoder: true, params: [LAMP_PARAM, { key: "white", label: "plugin.smart-home.param.white", type: "number", defaultValue: 0, keyOnly: true }] },
        { id: "lamps_off", name: "plugin.smart-home.action.lamps_off.name", description: "plugin.smart-home.action.lamps_off.desc", isWidget: true, supportsEncoder: false, params: [] },
      ],
      settings: [
        { key: "haUrl", label: "plugin.smart-home.setting.haUrl.label", type: "text", placeholder: "plugin.smart-home.setting.haUrl.placeholder", managed: true },
        { key: "haToken", label: "plugin.smart-home.setting.haToken.label", type: "password", managed: true },
        { key: "tuyaOrder", label: "plugin.smart-home.name", type: "password", once: true, managed: true },
        { key: "lights", label: "plugin.smart-home.name", type: "textarea", readOnly: true, managed: true },
      ],
    },
  ];
  private selected: string | null;
  /** Milliseconds a request takes; 0 in tests. */
  latency = 120;
  sendStepMs = 450;

  constructor(private readonly env: { platform?: "macos" | "windows"; language?: string } = {}) {
    const icon = sampleIcon();
    const iconId = iconIdOf(icon);
    this.icons.set(iconId, icon);
    const studio = studioLayout(iconId);
    this.decks.push(
      {
        device: { ...this.device("dp-7b-5c2e91", "Studio", "waveshare-esp32-s3-touch-lcd-7b", 1024, 600, "rect", true, true, true, "usb", sync("synced")), light: true },
        doc: studio,
        onDeck: cloneJson(studio),
        syncedRevision: 7,
        edited: false,
        sendRequested: false,
        failNext: null,
        lastLink: "usb",
      },
      {
        device: this.device("dp-35-a04f17", "Desk", "lcdwiki-es3c35p", 320, 480, "rect", true, true, true, "bluetooth", sync("conflict")),
        doc: deskLayout(),
        onDeck: deskOnDeck(),
        syncedRevision: 3,
        edited: true,
        sendRequested: false,
        failNext: null,
        lastLink: "bluetooth",
      },
      {
        device: this.device("dp-c3-77b0d2", "Round", "esp32-2424s012", 240, 240, "round", false, true, false, null, sync("draft")),
        doc: roundLayout(),
        onDeck: null,
        syncedRevision: 0,
        edited: true,
        sendRequested: false,
        failNext: null,
        lastLink: "bluetooth",
      },
    );
    this.selected = this.decks[0]!.device.deviceId;
  }

  private device(
    deviceId: string, name: string, boardId: string, width: number, height: number, shape: "rect" | "round",
    usbHid: boolean, ble: boolean, wifi: boolean, link: LinkKind | null, s: Sync,
  ): Device {
    return { deviceId, name, boardId, width, height, shape, usbHid, ble, wifi, connected: link !== null, link, firmwareVersion: "0.3.0", firmwareMismatch: false, sync: s };
  }

  // ---- Transport ----------------------------------------------------------------------------------------------------

  listen(handler: (message: unknown) => void): void {
    this.listener = handler;
  }

  send(text: string): void {
    const req = JSON.parse(text) as { id: number; method: string; params: Record<string, unknown> };
    setTimeout(() => {
      try {
        const result = this.handle(req.method, req.params ?? {});
        this.reply({ id: req.id, result });
      } catch (e) {
        const code = e instanceof MockError ? e.code : "bad_request";
        this.reply({ id: req.id, error: { code, detail: e instanceof Error ? e.message : String(e) } });
      }
    }, this.latency);
  }

  private reply(message: unknown) {
    this.listener(JSON.stringify(message));
  }

  emit<E extends keyof Events>(event: E, params: Events[E]) {
    setTimeout(() => this.reply({ event, params }), 0);
  }

  private deck(deviceId: unknown): MockDeck {
    const d = this.decks.find((x) => x.device.deviceId === deviceId);
    if (!d) throw new MockError("not_found");
    return d;
  }

  private handle(method: string, p: Record<string, unknown>): unknown {
    switch (method) {
      case "app.info": {
        const platform = this.env.platform ?? (/Mac/i.test(navigator.platform) ? "macos" : "windows");
        return { platform, appVersion: "0.3.0-mock", language: pickLocale([this.env.language ?? "", ...navigator.languages]) };
      }
      case "devices.list":
        return { devices: this.decks.map((d) => cloneJson(d.device)), selected: this.selected };
      case "device.rename": {
        const d = this.deck(p.deviceId);
        const name = String(p.name ?? "").trim();
        if (name.length > 40) throw new MockError("bad_request");
        d.device.name = name || `DeckPult ${d.device.deviceId.replace(/[^0-9a-f]/gi, "").slice(-4).toUpperCase()}`;
        this.devicesChanged();
        return {};
      }
      case "device.forget": {
        const d = this.deck(p.deviceId);
        if (d.device.connected) throw new MockError("busy");
        this.decks.splice(this.decks.indexOf(d), 1);
        if (this.selected === d.device.deviceId) this.selected = this.decks[0]?.device.deviceId ?? null;
        this.devicesChanged();
        return {};
      }
      case "layout.get": {
        const d = this.deck(p.deviceId);
        return { layout: d.doc ? cloneJson(d.doc) : null, sync: d.device.sync };
      }
      case "layout.save": {
        const d = this.deck(p.deviceId);
        const layout = cloneJson(p.layout as LayoutDoc);
        if (!layout || layout.format !== 1 || !Array.isArray(layout.pages) || layout.pages.length < 1) throw new MockError("invalid_layout");
        const known = new Set(["format", "layoutId", "revision", "startPageId", "rotation", "wallpaper", "transition", "pages"]);
        if (Object.keys(layout).some((k) => !known.has(k))) throw new MockError("invalid_layout");
        if (!layout.layoutId || layout.layoutId === "default") layout.layoutId = crypto.randomUUID?.() ?? "mock-" + Date.now();
        // The app owns the revision.
        layout.revision = d.doc?.revision ?? 0;
        const changed = JSON.stringify(layout) !== JSON.stringify(d.doc);
        d.doc = layout;
        if (changed) {
          d.edited = true;
          if (d.device.sync.state === "synced" || d.device.sync.state === "none") this.setSync(d, sync("draft"));
        }
        return { layout: cloneJson(layout) };
      }
      case "layout.send": {
        const d = this.deck(p.deviceId);
        if (!d.doc) throw new MockError("not_found");
        if (d.device.sync.state === "conflict") throw new MockError("busy");
        d.sendRequested = true;
        if (!d.device.connected) this.setSync(d, sync("pending"));
        else void this.runSend(d);
        return {};
      }
      case "layout.resolve": {
        const d = this.deck(p.deviceId);
        if (p.keep === "computer") {
          d.sendRequested = true;
          if (d.device.connected) void this.runSend(d);
          else this.setSync(d, sync("pending"));
        } else if (p.keep === "deck") void this.runPull(d);
        else throw new MockError("bad_request");
        return {};
      }
      case "icon.put": {
        const file = fromBase64(String(p.data ?? ""));
        if (typeof decodeIcon(file) === "string") throw new MockError("invalid_icon");
        const iconId = iconIdOf(file);
        this.icons.set(iconId, file);
        return { iconId };
      }
      case "icon.get": {
        const file = this.icons.get(String(p.iconId));
        if (!file) throw new MockError("not_found");
        return { data: toBase64(file) };
      }
      case "tiles.get":
        return { tiles: cloneJson(this.tileValues.get(this.deck(p.deviceId).device.deviceId) ?? []) };
      case "actions.get": {
        const d = this.deck(p.deviceId);
        const cfg = this.hostActions.get(d.device.deviceId) ?? { format: 1, bindings: {}, appRules: [], autoSwitchEnabled: true };
        return { config: cloneJson(cfg), approvedHashes: [...this.approvedHashes].sort() };
      }
      case "actions.save": {
        const d = this.deck(p.deviceId);
        const cfg = cloneJson(p.config as HostActionsConfig);
        this.hostActions.set(d.device.deviceId, cfg);
        return { config: cloneJson(cfg), approvedHashes: [...this.approvedHashes].sort() };
      }
      case "actions.approve": {
        const cmd = String(p.command ?? "");
        const wd = String(p.workingDir ?? "");
        if (!cmd.trim()) throw new MockError("bad_request");
        const hash = commandHash(cmd, wd);
        this.approvedHashes.add(hash);
        return { hash, approvedHashes: [...this.approvedHashes].sort() };
      }
      case "actions.revoke": {
        const hash = String(p.hash ?? "");
        this.approvedHashes.delete(hash);
        return { approvedHashes: [...this.approvedHashes].sort() };
      }
      case "actions.test": {
        const d = this.deck(p.deviceId);
        const cfg = this.hostActions.get(d.device.deviceId);
        const action = cfg?.bindings[`${p.pageId}/${p.keyId}`];
        if (!action) return { ok: false, error: "not_configured" };
        if (action.kind === "shell" && !this.approvedHashes.has(commandHash(action.command, action.workingDir ?? ""))) {
          return { ok: false, error: "not_approved" };
        }
        return { ok: true };
      }
      case "apps.list":
        return { apps: cloneJson(this.installedApps) };
      case "apps.approval":
      case "apps.approve":
      case "apps.revoke": {
        const app = String(p.app ?? "").trim();
        if (method === "apps.approve") this.approvedApps.add(app);
        if (method === "apps.revoke") this.approvedApps.delete(app);
        return { needed: /^[/~]/.test(app) && !app.startsWith("/Applications/"), approved: this.approvedApps.has(app) };
      }
      case "plugins.list":
        return { plugins: cloneJson(this.mockPlugins), connected: true };
      case "plugins.getSettings": {
        const id = String(p.pluginId ?? "");
        return { settings: cloneJson(this.pluginSettings.get(id) ?? {}) };
      }
      case "plugins.saveSettings": {
        const id = String(p.pluginId ?? "");
        const settings = cloneJson((p.settings as Record<string, unknown>) ?? {});
        const merged = { ...this.pluginSettings.get(id), ...settings };
        this.pluginSettings.set(id, merged);
        return { settings: cloneJson(merged) };
      }
      default:
        throw new MockError("unknown_method");
    }
  }

  /** Plays the computer's part: new live values on a deck's tiles. */
  setTileValues(deviceId: string, tiles: LiveTile[]) {
    this.tileValues.set(deviceId, tiles);
    this.emit("tiles.changed", { deviceId, tiles: cloneJson(tiles) });
  }

  private setSync(d: MockDeck, s: Sync) {
    d.device.sync = s;
    this.emit("sync.changed", { deviceId: d.device.deviceId, sync: s });
  }

  private devicesChanged() {
    this.emit("devices.changed", { devices: this.decks.map((d) => cloneJson(d.device)) });
  }

  private wait(ms: number) {
    return new Promise((r) => setTimeout(r, ms));
  }

  private async runSend(d: MockDeck) {
    if (d.device.sync.state === "sending" || !d.doc) return;
    const pages = d.doc.pages.length;
    const steps = pages + 3;
    const editedBefore = JSON.stringify(d.doc);
    for (let i = 0; i <= steps; i++) {
      this.setSync(d, sync("sending", i / steps));
      await this.wait(this.sendStepMs);
      if (!d.device.connected) {
        this.setSync(d, sync("failed", null, "link"));
        return;
      }
      if (i === Math.floor(steps / 2) && d.failNext) {
        const error = d.failNext;
        d.failNext = null;
        this.setSync(d, sync("failed", null, error));
        return;
      }
    }
    const revision = Math.max(d.doc.revision ?? 0, d.onDeck?.revision ?? 0) + 1;
    d.doc.revision = revision;
    d.onDeck = cloneJson(d.doc);
    d.syncedRevision = revision;
    d.sendRequested = false;
    // Edits saved during the send stay edited.
    d.edited = JSON.stringify({ ...d.doc, revision: 0 }) !== JSON.stringify({ ...JSON.parse(editedBefore), revision: 0 });
    this.setSync(d, sync(d.edited ? "draft" : "synced"));
  }

  private async runPull(d: MockDeck) {
    if (!d.onDeck) return;
    for (let i = 0; i <= 4; i++) {
      this.setSync(d, sync("pulling", i / 4));
      await this.wait(250);
    }
    d.doc = cloneJson(d.onDeck);
    d.syncedRevision = d.doc.revision ?? 0;
    d.edited = false;
    d.sendRequested = false;
    this.emit("layout.changed", { deviceId: d.device.deviceId, layout: cloneJson(d.doc) });
    this.setSync(d, sync("synced"));
  }

  // ---- Controls for the developer panel --------------------------------------------------------------------------

  setConnected(deviceId: string, connected: boolean) {
    const d = this.deck(deviceId);
    d.device.connected = connected;
    d.device.link = connected ? d.lastLink : null;
    this.devicesChanged();
    if (connected && d.sendRequested) void this.runSend(d);
  }

  /** The deck got another layout revision, e.g. from another computer. */
  changeOnDeck(deviceId: string) {
    const d = this.deck(deviceId);
    const base = cloneJson(d.onDeck ?? d.doc ?? roundLayout());
    base.revision = (base.revision ?? 0) + 2;
    const page = base.pages[0]!;
    page.name = `${page.name ?? ""} *`.slice(0, 40);
    d.onDeck = base;
    if (d.edited || d.sendRequested) this.setSync(d, sync("conflict"));
    else void this.runPull(d);
  }

  failNextSend(deviceId: string, error: SyncError | null) {
    this.deck(deviceId).failNext = error;
  }

  selectFromMenu(deviceId: string) {
    this.selected = deviceId;
    this.emit("device.select", { deviceId });
  }
}

class MockError extends Error {
  constructor(readonly code: string) {
    super(code);
  }
}
