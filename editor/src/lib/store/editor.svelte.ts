// The editor's state: decks, the open document with undo, selection, saving and sync. Components read it and call
// its methods; everything that changes the document goes through apply(), so undo and autosave never miss an edit.
import { exportLayoutJson, parseImportedPreset, presetFileName } from "../presets/io";
import { HOME_PACK, HOME_TILE, LAMP_PLUGIN, lampsFrom, usable } from "../host/lamps";
import { PRESETS, type PresetPack, appendPresetPages, fillLamps, fitDevicePages, preparePreset } from "../presets/presets";
import { copyActions } from "../model/copy-actions";
import { type ReflowResult, ownGrids, reflowLayout, turnLayout } from "../model/reflow";
import { Bridge, nativeTransport } from "../bridge/client";
import { MockApp } from "../bridge/mock";
import {
  BridgeError,
  type AppInfo,
  type AppRule,
  type Device,
  type HostAction,
  type HostActionsConfig,
  type InstalledAppInfo, type LiveTile,
  type PluginManifest,
  type PluginProblem,
  type Sync,
} from "../bridge/types";
import { commandHash } from "../host/sha256";
import { type Rotation, type Screen, autoMode, pageGrid, screenOf, turned } from "../geometry/screen";
import { type Platform } from "../hid/keys";
import { CATALOGS, type Locale, type MessageKey, type Params, createTranslator, isMessageKey } from "../i18n";
import { UPLOADED_ICON, decodeIcon, fromBase64, toBase64, toRgba } from "../icons/dpi";
import {
  type Grid,
  type Landing,
  addPage,
  addTile,
  deletePage,
  deleteTile,
  duplicatePage,
  freeCell,
  insertTile,
  isOrdered,
  moveTile,
  moveToPage,
  movePage,
  updateTile,
  reorderTile,
  resizeTile,
  setTransition,
  setWallpaper,
  transitionName,
} from "../model/commands";
import { MAX_PAGES, MAX_TEXT_BYTES, MAX_TILES, cloneJson, cutToBytes, emptyDocument, setField, findPage, isEditable, pageMode, placeOf, rotationOf, startPageId, withPlace, type Place } from "../model/doc";
import type { LayoutDoc, Page, Tile, TransitionName } from "../model/types";
import { type Issue, hasErrors, validate } from "../model/validate";
import type { PaletteItem } from "../model/palette";
import { type Cargo, Carry, type Spot } from "./carry.svelte";
import { Saver } from "./saver";

export interface Toast {
  id: number;
  text: string;
  kind: "info" | "error";
  action?: { label: string; run: () => void };
}

interface HistoryEntry {
  doc: LayoutDoc;
  pageIndex: number;
  key: string | null;
  /** Set when the step also replaced what the keys do. */
  actions?: HostActionsConfig;
  /** What to put back when the step changed what single keys do: the actions by "page/key", null = none. */
  bindings?: Record<string, HostAction | null>;
}

/** Another deck's pages laid out for this one, and what their keys do. */
export interface DeckCopy extends ReflowResult {
  actions: HostActionsConfig;
}

const COALESCE_MS = 1200;
/** After the last save this long until the deck gets the changes. */
const AUTO_SEND_MS = 700;
const MAX_HISTORY = 200;

export class Editor {
  // ---- App and decks ----
  locale = $state<Locale>("en");
  platform = $state<Platform>("macos");
  appVersion = $state("");
  mock: MockApp | null = null;
  ready = $state(false);
  startupError = $state<string | null>(null);
  devices = $state<Device[]>([]);
  deviceId = $state<string | null>(null);

  // ---- Document ----
  doc = $state<LayoutDoc | null>(null);
  loading = $state(false);
  /** The document has a format this editor does not know: shown, never changed. */
  foreignFormat = $state(false);
  sync = $state<Sync>({ state: "none", progress: null, error: null });
  saveError = $state<string | null>(null);
  saving = $state(false);

  // ---- Selection and view ----
  pageIndex = $state(0);
  selectedKey = $state<string | null>(null);
  ringPage = $state(0);
  /** Incremented on page switches so the live preview plays the configured transition animation. */
  navSeq = $state(0);
  navDir = $state<"left" | "right" | "up" | "down" | "none">("none");
  /** Pages opened through folders in the preview, to go back. */
  trail = $state<number[]>([]);
  clipboard = $state<Tile | null>(null);
  /** The preview shows the selected toggle in its "on" look (while the inspector edits that state). */
  showOnState = $state(false);
  conflictOpen = $state(false);
  smartHomeOpen = $state(false);
  presetsOpen = $state(false);
  /** What the user's keyboard layout prints on each key position, where the web view tells (labels only). */
  layoutMap = $state<ReadonlyMap<string, string> | null>(null);
  toasts = $state<Toast[]>([]);
  iconUrls = $state<Record<string, string>>({});
  hostActions = $state<HostActionsConfig>({ format: 1, bindings: {}, appRules: [], autoSwitchEnabled: true });
  approvedHashes = $state<string[]>([]);
  /** Live values of the shown deck's tiles, by "page/key". Empty while it is not connected. */
  private live = $state.raw<ReadonlyMap<string, LiveTile>>(new Map());
  installedApps = $state<InstalledAppInfo[]>([]);
  plugins = $state<PluginManifest[]>([]);
  pluginsConnected = $state(false);
  pluginProblem = $state<PluginProblem | null>(null);
  private hostSaveTimer: ReturnType<typeof setTimeout> | undefined;

  private past = $state<HistoryEntry[]>([]);
  private future = $state<HistoryEntry[]>([]);
  private lastCoalesce: { key: string; at: number } | null = null;
  private bridge!: Bridge;
  private saver: Saver<LayoutDoc> | null = null;
  private saverDevice: string | null = null;
  private toastId = 0;
  private iconRequests = new Set<string>();
  private iconRetry: ReturnType<typeof setTimeout> | undefined;
  private iconRetries = 0;

  /** What the pointer drags over the editor. */
  readonly carry = new Carry(this);
  /** Changes are saved but not handed to the deck yet; they go on their own (D-093). */
  sendSoon = $state(false);
  private sendTimer: ReturnType<typeof setTimeout> | undefined;

  readonly t = (key: MessageKey, params?: Params) => createTranslator(this.locale)(key, params);
  /** A text from a plugin's manifest: a key of the catalogs, or the plain text of a third-party plugin (docs/PLUGINS.md). */
  readonly pluginText = (text = "") => (isMessageKey(text) ? this.t(text) : text);

  device = $derived(this.devices.find((d) => d.deviceId === this.deviceId) ?? null);
  private nativeScreen = $derived<Screen | null>(this.device ? screenOf(this.device) : null);
  rotation = $derived<Rotation>(rotationOf(this.doc));
  wallpaper = $derived<string>(this.doc?.wallpaper ?? "");
  transition = $derived<TransitionName>(transitionName(this.doc));
  /** The deck's screen as the layout turns it. */
  screen = $derived<Screen | null>(this.nativeScreen ? turned(this.nativeScreen, this.rotation) : null);
  page = $derived<Page | null>(this.doc?.pages[this.pageIndex] ?? null);
  canUndo = $derived(this.past.length > 0);
  canRedo = $derived(this.future.length > 0);
  issues = $derived<Issue[]>(this.doc ? validate(this.doc, this.screen) : []);
  blocked = $derived(hasErrors(this.issues));
  editable = $derived(!!this.doc && !this.foreignFormat);

  /** The grid the deck uses for the current page. */
  grid = $derived<Grid>(this.screen && this.page ? pageGrid(this.screen, this.page.cols ?? 0, this.page.rows ?? 0) : { cols: 1, rows: 1 });
  mode = $derived(this.screen && this.page ? (pageMode(this.page) ?? autoMode(this.screen)) : "grid");
  ordered = $derived(this.mode !== "grid");
  selectedTile = $derived<Tile | null>(this.page?.tiles?.find((t) => t.keyId === this.selectedKey) ?? null);

  // ---- Start ----------------------------------------------------------------------------------------------------

  async init(env: { platform?: Platform; language?: string } = {}) {
    const native = nativeTransport();
    if (native) this.bridge = new Bridge(native);
    else {
      this.mock = new MockApp(env);
      this.bridge = new Bridge(this.mock);
    }
    this.bridge.on("devices.changed", ({ devices }) => this.devicesChanged(devices));
    this.bridge.on("tiles.changed", ({ deviceId, tiles }) => this.tilesChanged(deviceId, tiles));
    this.bridge.on("device.select", ({ deviceId }) => void this.selectDevice(deviceId));
    this.bridge.on("home.open", () => (this.smartHomeOpen = true));
    this.bridge.on("presets.open", () => (this.presetsOpen = true));
    this.bridge.on("layout.changed", ({ deviceId, layout }) => this.layoutChanged(deviceId, layout));
    this.bridge.on("sync.changed", ({ deviceId, sync }) => this.syncChanged(deviceId, sync));
    const kb = (navigator as Navigator & { keyboard?: { getLayoutMap?: () => Promise<ReadonlyMap<string, string>> } }).keyboard;
    kb?.getLayoutMap?.().then((m) => (this.layoutMap = m)).catch(() => {});
    try {
      const info: AppInfo = await this.bridge.request("app.info", {});
      this.locale = (["en", "de", "uk"] as const).includes(info.language) ? info.language : "en";
      this.platform = info.platform === "windows" ? "windows" : "macos";
      this.appVersion = info.appVersion;
      document.documentElement.lang = this.locale;
      document.title = this.t("editor.window_title");
      const list = await this.bridge.request("devices.list", {});
      this.devices = list.devices;
      this.ready = true;
      void this.bridge
        .request("apps.list", {})
        .then(({ apps }) => {
          this.installedApps = apps;
        })
        .catch(() => {});
      void this.refreshPlugins();
      const first = list.selected ?? list.devices[0]?.deviceId ?? null;
      if (first) await this.selectDevice(first);
    } catch (e) {
      this.startupError = this.errorText(e);
      this.ready = true;
    }
  }

  get transportKind() {
    return this.bridge?.transport.kind ?? "mock";
  }

  // ---- Decks -------------------------------------------------------------------------------------------------------

  private devicesChanged(devices: Device[]) {
    this.devices = devices;
    const current = devices.find((d) => d.deviceId === this.deviceId);
    if (current) this.sync = current.sync;
    else if (this.deviceId) {
      this.deviceId = null;
      this.doc = null;
      const next = devices[0]?.deviceId;
      if (next) void this.selectDevice(next);
    }
  }

  private tilesChanged(deviceId: string, tiles: LiveTile[]) {
    if (deviceId === this.deviceId) this.live = new Map(tiles.map((t) => [`${t.pageId}/${t.keyId}`, t]));
  }

  /** What the computer shows on a tile now; null for a tile without an action that does so. */
  liveTile(pageId: string, keyId: string): LiveTile | null {
    return this.hostBinding(pageId, keyId) ? (this.live.get(`${pageId}/${keyId}`) ?? null) : null;
  }

  async selectDevice(deviceId: string) {
    if (deviceId === this.deviceId && this.doc) return;
    this.carry.cancel();
    await this.flushSave();
    this.sendNow();
    this.deviceId = deviceId;
    this.doc = null;
    this.foreignFormat = false;
    this.past = [];
    this.future = [];
    this.trail = [];
    this.pageIndex = 0;
    this.selectedKey = null;
    this.ringPage = 0;
    this.saveError = null;
    this.loading = true;
    this.live = new Map();
    this.hostActions = { format: 1, bindings: {}, appRules: [], autoSwitchEnabled: true };
    clearTimeout(this.hostSaveTimer);
    this.saver = this.makeSaver(deviceId);
    try {
      const { layout, sync } = await this.bridge.request("layout.get", { deviceId });
      if (this.deviceId !== deviceId) return;
      this.sync = sync;
      this.setDocument(layout);
      void this.bridge
        .request("tiles.get", { deviceId })
        .then(({ tiles }) => this.tilesChanged(deviceId, tiles))
        .catch(() => {}); // an app without live values
      void this.bridge
        .request("actions.get", { deviceId })
        .then(({ config, approvedHashes }) => {
          if (this.deviceId !== deviceId) return;
          this.hostActions = config;
          this.approvedHashes = approvedHashes;
        })
        .catch(() => {});
    } catch (e) {
      if (this.deviceId === deviceId) this.toast(this.errorText(e), "error");
    } finally {
      if (this.deviceId === deviceId) this.loading = false;
    }
  }

  private setDocument(layout: LayoutDoc | null) {
    this.foreignFormat = !!layout && layout.format !== 1;
    this.doc = layout;
    if (!layout) return;
    const start = findPage(layout, startPageId(layout));
    this.pageIndex = Math.max(0, start);
    this.selectedKey = null;
    this.ringPage = 0;
    this.navDir = "none";
    this.trail = [];
  }

  async renameDevice(deviceId: string, name: string) {
    try {
      await this.bridge.request("device.rename", { deviceId, name });
      const list = await this.bridge.request("devices.list", {});
      this.devicesChanged(list.devices);
    } catch (e) {
      this.toast(this.errorText(e), "error");
    }
  }

  async forgetDevice(deviceId: string) {
    try {
      if (deviceId === this.deviceId) this.saver?.drop();
      await this.bridge.request("device.forget", { deviceId });
      const list = await this.bridge.request("devices.list", {});
      this.devicesChanged(list.devices);
    } catch (e) {
      this.toast(e instanceof BridgeError && e.code === "busy" ? this.t("editor.error.forget_connected") : this.errorText(e), "error");
    }
  }

  // ---- Saving and sync ----------------------------------------------------------------------------------------------

  private makeSaver(deviceId: string): Saver<LayoutDoc> {
    this.saverDevice = deviceId;
    return new Saver<LayoutDoc>({
      save: async (doc) => {
        this.saving = true;
        try {
          return (await this.bridge.request("layout.save", { deviceId, layout: doc })).layout;
        } finally {
          this.saving = false;
        }
      },
      saved: (stored) => {
        this.saveError = null;
        // The app assigns layoutId and owns revision; edits made meanwhile stay.
        if (this.deviceId === deviceId && this.doc) this.adoptIds(stored);
        this.scheduleSend(deviceId);
      },
      failed: (e) => {
        if (this.deviceId === deviceId) this.saveError = this.errorText(e);
      },
    });
  }

  /** Hands saved changes to the deck after a short pause. Problems and conflicts wait for the user. */
  private scheduleSend(deviceId: string) {
    if (deviceId !== this.deviceId) {
      // Saved while another deck was being opened.
      void this.bridge.request("layout.send", { deviceId }).catch(() => {});
      return;
    }
    clearTimeout(this.sendTimer);
    this.sendSoon = !this.blocked && this.sync.state !== "conflict";
    // During a transfer: when it ends (syncChanged).
    if (!this.sendSoon || this.sync.state === "sending" || this.sync.state === "pulling") return;
    this.sendTimer = setTimeout(() => {
      // Changed again meanwhile: the next save starts over.
      if (deviceId !== this.deviceId || !this.sendSoon || this.saver?.dirty) return;
      this.sendSoon = false;
      if (this.blocked) return;
      this.bridge.request("layout.send", { deviceId }).catch((e: unknown) => {
        if (!(e instanceof BridgeError && e.code === "busy")) this.toast(this.errorText(e), "error");
      });
    }, AUTO_SEND_MS);
  }

  /** Before another deck opens: what still waits for the pause goes now. */
  private sendNow() {
    clearTimeout(this.sendTimer);
    if (this.sendSoon && this.deviceId && !this.blocked) void this.bridge.request("layout.send", { deviceId: this.deviceId }).catch(() => {});
    this.sendSoon = false;
  }

  private adoptIds(from: LayoutDoc) {
    if (!this.doc) return;
    if (this.doc.layoutId === from.layoutId && this.doc.revision === from.revision) return;
    const next = { ...this.doc };
    if (from.layoutId !== undefined) next.layoutId = from.layoutId;
    if (from.revision !== undefined) next.revision = from.revision;
    this.doc = next;
    // Keep undo entries consistent with the ids the app now uses.
    const fix = (h: HistoryEntry) => ({ ...h, doc: { ...h.doc, layoutId: next.layoutId, revision: next.revision } });
    this.past = this.past.map(fix);
    this.future = this.future.map(fix);
  }

  async flushSave(): Promise<boolean> {
    if (!this.saver) return true;
    return this.saver.flush();
  }

  private layoutChanged(deviceId: string, layout: LayoutDoc) {
    if (deviceId !== this.deviceId) return;
    // A pull replaced the document: it wins, and undo starts over.
    this.saver?.drop();
    this.carry.cancel();
    clearTimeout(this.sendTimer);
    this.sendSoon = false;
    const keepPage = this.page?.pageId;
    this.setDocument(layout);
    this.retryMissingIcons(true);
    this.past = [];
    this.future = [];
    const again = keepPage ? findPage(layout, keepPage) : -1;
    if (again >= 0) this.pageIndex = again;
    this.toast(this.t("editor.sync.replaced"));
  }

  private syncChanged(deviceId: string, sync: Sync) {
    const d = this.devices.find((x) => x.deviceId === deviceId);
    if (d) this.devices = this.devices.map((x) => (x.deviceId === deviceId ? { ...x, sync } : x));
    if (deviceId !== this.deviceId) return;
    const before = this.sync.state;
    this.sync = sync;
    this.retryMissingIcons(true);
    // After a send the app has given the layout a new revision: take it over without touching the edits.
    if (before === "sending" && sync.state !== "sending")
      void this.bridge.request("layout.get", { deviceId }).then(({ layout }) => {
        if (layout && this.deviceId === deviceId) this.adoptIds(layout);
      });
    if (this.sendSoon) {
      if (sync.state === "conflict") this.sendSoon = false;
      else if (before === "sending" || before === "pulling") this.scheduleSend(deviceId);
    }
  }

  async send() {
    if (!this.deviceId || !this.doc) return;
    // During a conflict the app answers busy: the user decides first.
    if (this.sync.state === "conflict") {
      this.conflictOpen = true;
      return;
    }
    if (this.blocked) {
      this.toast(this.t("editor.send.blocked"), "error");
      return;
    }
    const deviceId = this.deviceId;
    clearTimeout(this.sendTimer);
    const saved = await this.flushSave();
    clearTimeout(this.sendTimer);
    this.sendSoon = false;
    if (!saved) {
      this.toast(this.saveError ?? this.t("editor.error.generic"), "error");
      return;
    }
    try {
      await this.bridge.request("layout.send", { deviceId });
    } catch (e) {
      this.toast(this.errorText(e), "error");
    }
  }

  async resolve(keep: "computer" | "deck") {
    if (!this.deviceId) return;
    if (keep === "computer" && !(await this.flushSave())) return;
    try {
      await this.bridge.request("layout.resolve", { deviceId: this.deviceId, keep });
    } catch (e) {
      this.toast(this.errorText(e), "error");
    }
  }

  /** Loads another deck's layout, re-flowed for this deck's screen (not applied yet). */
  async copyPreview(sourceId: string): Promise<DeckCopy | null> {
    if (!this.screen || !this.deviceId) return null;
    try {
      const { layout } = await this.bridge.request("layout.get", { deviceId: sourceId });
      if (!layout || layout.format !== 1) {
        this.toast(this.t("editor.copy.nothing"), "error");
        return null;
      }
      const { config } = await this.bridge.request("actions.get", { deviceId: sourceId });
      if (!this.screen) return null;
      const result = reflowLayout(layout, this.screen, { layoutId: this.doc?.layoutId, revision: this.doc?.revision }, (name, n) =>
        this.t("editor.copy.page_name", { name, n }),
      ownGrids(layout, this.screen));
      return { ...result, actions: copyActions(config, result) };
    } catch (e) {
      this.toast(this.errorText(e), "error");
      return null;
    }
  }

  /** Replaces this deck's pages and what their keys do with a copy of another deck's (one undo step). */
  async copyDeck(copy: DeckCopy): Promise<void> {
    const before = this.hostActions;
    const hadLayout = this.doc !== null;
    const last = this.past.at(-1);
    this.applyCopy(copy);
    if (hadLayout) {
      const step = this.past.at(-1);
      if (!step || step === last) return; // Not taken: this layout cannot be edited.
      this.past = [...this.past.slice(0, -1), { ...step, actions: before }];
    }
    this.hostActions = copy.actions;
    await this.saveHostActionsNow(true);
  }

  /** Replaces this deck's pages with a copy (one undo step); a deck without a layout gets one. */
  applyCopy(result: ReflowResult) {
    if (!this.doc) {
      this.setDocument(result.doc);
      this.saver?.changed(result.doc);
      return;
    }
    this.apply(
      () => ({
        ...result.doc,
        rotation: this.doc?.rotation,
        wallpaper: result.doc.wallpaper ?? this.doc?.wallpaper,
        transition: result.doc.transition ?? this.doc?.transition,
        layoutId: this.doc?.layoutId,
        revision: this.doc?.revision,
      }),
      { select: null, page: 0 },
    );
    this.trail = [];
  }

  /** Turns the whole deck; the tiles are laid out for the new shape (one undo step). */
  turn(rotation: Rotation) {
    const native = this.nativeScreen;
    if (native && rotation !== this.rotation) this.apply((doc) => turnLayout(doc, native, rotation));
    this.ringPage = 0;
  }

  /** Turns the whole deck 90 degrees clockwise (one undo step). */
  turnClockwise() {
    this.turn((((this.rotation + 90) % 360) as Rotation));
  }

  /** Sets the deck background wallpaper (empty string = solid dark). */
  setWallpaper(wallpaper: string) {
    this.apply((doc) => setWallpaper(doc, wallpaper));
  }

  /** Sets the page transition animation style and previews it immediately. */
  setTransition(name: TransitionName) {
    this.apply((doc) => setTransition(doc, name));
    this.replayTransition();
  }

  /** Replays the current page transition in the live preview. */
  replayTransition(dir: "left" | "right" | "up" | "down" = "left") {
    this.navDir = dir;
    this.navSeq += 1;
  }

  /** A pack laid out for this deck. */
  private preparePack(pack: PresetPack): ReflowResult {
    const { preset, grids } = pack.bindings ? fitDevicePages(pack, this.screen!) : { preset: pack, grids: undefined };
    const result = preparePreset(preset, this.platform, this.screen!, { layoutId: this.doc?.layoutId, revision: this.doc?.revision }, (name, n) =>
      this.t("editor.copy.page_name", { name, n }),
    grids);
    // A lamp's page takes no swipes, so that a finger beside a bar does not leave it. In parts, it needs them.
    if (pack.bindings && result.extraPages) result.doc.pages = result.doc.pages.map((page) => setField(page, "swipes", undefined));
    return result;
  }

  /** Applies a bundled starter pack by replacing the layout or appending its pages (one undo step). */
  async applyPreset(pack: PresetPack, mode: "append" | "replace"): Promise<boolean> {
    if (!this.screen || !this.deviceId) return false;
    const deviceId = this.deviceId;
    const preset = pack.bindings ? fillLamps(pack, usable(lampsFrom(await this.getPluginSettings(LAMP_PLUGIN)))) : pack;
    if (deviceId !== this.deviceId) return false;
    const result = this.preparePack(preset);
    if (!this.doc || mode === "replace") {
      this.applyCopy(result);
      this.bindPreset(preset, 0);
      this.toast(this.t("editor.presets.applied", { name: this.t(`preset.${preset.id}.title` as MessageKey) }), "info", {
        label: this.t("editor.undo"),
        run: () => this.undo(),
      });
      return true;
    }
    let addedAt = -1;
    const ok = this.apply(
      (doc) => {
        const merged = appendPresetPages(doc, result.doc);
        if (!merged) return null;
        addedAt = merged.firstAddedIndex;
        return merged.doc;
      },
      { select: null },
    );
    if (!ok) {
      this.toast(this.t("editor.page.limit", { max: 32 }), "error");
      return false;
    }
    if (addedAt >= 0) this.selectPage(addedAt);
    this.bindPreset(preset, addedAt);
    this.toast(this.t("editor.presets.added", { name: this.t(`preset.${preset.id}.title` as MessageKey) }), "info", {
      label: this.t("editor.undo"),
      run: () => this.undo(),
    });
    return true;
  }

  /**
   * The page with a tile per device, a page for each, and on the main page a tile that opens the first. "full": the main
   * page has no room for that tile. "exists": all is there already. Devices connected later are "extended", or "no_room".
   */
  async addSmartHome(): Promise<"added" | "extended" | "full" | "no_room" | "exists" | "failed"> {
    const pack = PRESETS.find((p) => p.id === HOME_PACK);
    if (!pack || !this.screen) return "failed";
    const hadLayout = this.doc !== null;
    const there = this.smartHomePage();
    if (!there && !(await this.applyPreset(pack, "append"))) return "failed";
    if (!this.doc) return "failed";
    if (!hadLayout) return "added"; // The lamps' page is the main page.
    const target = there ?? this.page?.pageId;
    if (there) {
      const more = await this.addNewDevices(pack, there);
      if (more) return more;
    }
    // The "Back" tiles of the devices' pages lead there too, but nobody finds it through them.
    const isDevicePage = (p: Page) =>
      (p.tiles ?? []).some((t) => {
        const a = this.hostBinding(p.pageId ?? "", t.keyId ?? "");
        return a?.kind === "plugin" && a.pluginId === LAMP_PLUGIN && Boolean(a.params.deviceId);
      });
    if (there && this.doc.pages.some((p) => !isDevicePage(p) && p.tiles?.some((t) => t.kind === "TILE_KIND_FOLDER" && t.targetPageId === there))) return "exists";
    const main = findPage(this.doc, startPageId(this.doc));
    const page = this.doc.pages[main];
    if (!target || !page?.pageId || page.pageId === target) return there ? "exists" : "added";
    const grid = pageGrid(this.screen, page.cols ?? 0, page.rows ?? 0);
    const tile: Tile = { keyId: "smart_home", kind: "TILE_KIND_FOLDER", label: cutToBytes(this.t("preset.home-smart.title"), MAX_TEXT_BYTES), iconId: "sym:home", targetPageId: target };
    // On a page whose tiles flow, `addTile` would push one out of sight.
    if (!freeCell(page, grid)) return "full";
    let keyId = "";
    this.apply((doc) => {
      const next = addTile(doc, main, grid, this.ordered, undefined, tile);
      keyId = next?.keyId ?? "";
      return next?.doc ?? null;
    });
    if (!keyId) return "full";
    this.setHostBinding(page.pageId, keyId, HOME_TILE);
    return "added";
  }

  /** Devices without a tile yet get one, and a page. Undefined: there are none. */
  private async addNewDevices(pack: PresetPack, there: string): Promise<"extended" | "no_room" | undefined> {
    const lamps = usable(lampsFrom(await this.getPluginSettings(LAMP_PLUGIN)));
    if (!this.doc || !this.screen) return undefined;
    const opens = (page: Page) =>
      (page.tiles ?? []).flatMap((t) => {
        const a = this.hostBinding(page.pageId ?? "", t.keyId ?? "");
        return a?.kind === "plugin" && a.pluginId === LAMP_PLUGIN && a.actionId === "lamp_open" ? [String(a.params.deviceId ?? "")] : [];
      });
    const shown = new Set(this.doc.pages.flatMap(opens));
    const fresh = lamps.filter((l) => !shown.has(l.value));
    if (fresh.length === 0) return undefined;
    const screen = this.screen;
    const bindings: Array<[string, string, HostAction]> = [];
    const done = this.apply((start) => {
      let doc = start;
      for (const lamp of fresh) {
        const index = doc.pages.findIndex((p) => (p.pageId === there || opens(p).length > 0) && freeCell(p, pageGrid(screen, p.cols ?? 0, p.rows ?? 0)));
        if (index < 0) return null;
        const filled = fillLamps(pack, [lamp]);
        const own = this.preparePack({ ...filled, layout: { ...filled.layout, pages: filled.layout.pages.slice(1) } });
        own.doc.pages = own.doc.pages.map((p) => ({ ...p, tiles: (p.tiles ?? []).map((t) => (t.kind === "TILE_KIND_FOLDER" ? setField(t, "targetPageId", there) : t)) }));
        const page = doc.pages[index]!;
        const tile: Tile = { keyId: "lamp", kind: "TILE_KIND_HOST", label: cutToBytes(lamp.label, MAX_TEXT_BYTES) };
        const tiled = addTile(doc, index, pageGrid(screen, page.cols ?? 0, page.rows ?? 0), this.ordered, undefined, tile);
        const merged = tiled && appendPresetPages(tiled.doc, own.doc);
        if (!tiled || !merged) return null;
        bindings.push([page.pageId!, tiled.keyId, { kind: "plugin", pluginId: LAMP_PLUGIN, actionId: "lamp_open", params: { deviceId: lamp.value } }]);
        for (const p of merged.doc.pages.slice(merged.firstAddedIndex))
          for (const t of p.tiles ?? []) if (filled.bindings?.[t.keyId ?? ""]) bindings.push([p.pageId!, t.keyId!, filled.bindings[t.keyId!]!]);
        doc = merged.doc;
      }
      return doc;
    });
    if (!done) return "no_room";
    for (const [pageId, keyId, action] of bindings) this.setHostBinding(pageId, keyId, action);
    return "extended";
  }

  /**
   * The name a device's page has from the device follows a new one, on every deck. Its tiles are renamed by the plugin.
   * On the open deck this is an undo step; the other decks are changed in the app and wait for "Send to deck" like any edit.
   */
  async renameDevicePage(id: string, from: string, to: string): Promise<void> {
    const name = cutToBytes(to.trim(), MAX_TEXT_BYTES);
    const old = cutToBytes(from, MAX_TEXT_BYTES);
    if (!name || name === old) return;
    const renamed = (doc: LayoutDoc, bindings: Record<string, HostAction>): LayoutDoc | null => {
      const its = (p: Page) =>
        p.name === old &&
        (p.tiles ?? []).some((t) => {
          const a = bindings[`${p.pageId ?? ""}/${t.keyId ?? ""}`];
          return a?.kind === "plugin" && a.pluginId === LAMP_PLUGIN && a.actionId !== "lamp_open" && a.params.deviceId === id;
        });
      return doc.pages.some(its) ? { ...doc, pages: doc.pages.map((p) => (its(p) ? { ...p, name } : p)) } : null;
    };
    const here = () => {
      if (this.doc && renamed(this.doc, this.hostActions.bindings)) this.apply((doc) => renamed(doc, this.hostActions.bindings) ?? doc);
    };
    const open = this.deviceId;
    here();
    for (const { deviceId } of this.devices.filter((d) => d.deviceId !== open)) {
      try {
        const { layout } = await this.bridge.request("layout.get", { deviceId });
        if (!layout || layout.format !== 1) continue;
        const { config } = await this.bridge.request("actions.get", { deviceId });
        const next = renamed(layout, config.bindings);
        if (!next) continue;
        // Opened here meanwhile: then it is edited like the open deck, so that no older copy is saved over it.
        if (this.deviceId === deviceId) here();
        else await this.bridge.request("layout.save", { deviceId, layout: next });
      } catch (e) {
        this.toast(this.errorText(e), "error");
      }
    }
  }

  /** The page made by `addSmartHome`: it has the key for all lamps and a device's tile. One still waiting for a device does not count. */
  private smartHomePage(): string | undefined {
    return this.doc?.pages.find((page) => {
      const actions = (page.tiles ?? []).map((t) => this.hostBinding(page.pageId ?? "", t.keyId ?? ""));
      const has = (test: (a: Extract<HostAction, { kind: "plugin" }>) => boolean) =>
        actions.some((a) => a?.kind === "plugin" && a.pluginId === LAMP_PLUGIN && test(a));
      return has((a) => a.actionId === "lamps_off") && has((a) => a.actionId === "lamp_open" && Boolean(a.params?.deviceId));
    })?.pageId;
  }

  /** What a pack's tiles do on this computer. Pages may have got new ids and tiles another page, so key ids count. */
  private bindPreset(preset: PresetPack, firstPage: number) {
    for (const page of this.doc?.pages.slice(firstPage) ?? []) {
      for (const tile of page.tiles ?? []) {
        const action = preset.bindings?.[tile.keyId ?? ""];
        if (action && page.pageId && tile.keyId) this.setHostBinding(page.pageId, tile.keyId, action);
      }
    }
  }

  /** Exports the open layout as a portable `.deckpult.json` file download. */
  exportCurrentLayout(): boolean {
    if (!this.doc) return false;
    const name = this.device?.name ?? "deckpult";
    const json = exportLayoutJson(this.doc, name);
    const blob = new Blob([json], { type: "application/json" });
    const url = URL.createObjectURL(blob);
    const a = document.createElement("a");
    a.href = url;
    a.download = presetFileName(name);
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
    this.toast(this.t("editor.presets.exported"));
    return true;
  }

  /** Imports a `.deckpult.json` file, reflowing its pages to the active deck's grid. */
  importLayoutJson(rawText: string, mode: "append" | "replace"): boolean {
    if (!this.screen || !this.deviceId) return false;
    const parsed = parseImportedPreset(rawText);
    if (!parsed.ok) {
      this.toast(this.t("editor.presets.import_invalid"), "error");
      return false;
    }
    const result = reflowLayout(
      parsed.doc,
      this.screen,
      { layoutId: this.doc?.layoutId, revision: this.doc?.revision },
      (name, n) => this.t("editor.copy.page_name", { name, n }),
    );
    if (!this.doc || mode === "replace") {
      this.applyCopy(result);
      this.toast(this.t("editor.presets.imported"), "info", {
        label: this.t("editor.undo"),
        run: () => this.undo(),
      });
      return true;
    }
    let addedAt = -1;
    const ok = this.apply(
      (doc) => {
        const merged = appendPresetPages(doc, result.doc);
        if (!merged) return null;
        addedAt = merged.firstAddedIndex;
        return merged.doc;
      },
      { select: null },
    );
    if (!ok) {
      this.toast(this.t("editor.page.limit", { max: 32 }), "error");
      return false;
    }
    if (addedAt >= 0) this.selectPage(addedAt);
    this.toast(this.t("editor.presets.imported"), "info", {
      label: this.t("editor.undo"),
      run: () => this.undo(),
    });
    return true;
  }

  /** Starts an empty layout for a deck that has none yet. */
  createLayout() {
    if (!this.deviceId) return;
    const doc = emptyDocument(this.t("editor.page.default_name"));
    this.setDocument(doc);
    this.saver?.changed(doc);
  }

  // ---- Editing --------------------------------------------------------------------------------------------------

  /**
   * Applies an edit. `coalesce` merges quick edits of the same field (typing) into one undo step.
   * Returns false when the edit was not possible.
   */
  apply(change: (doc: LayoutDoc) => LayoutDoc | null, opts: { coalesce?: string; select?: string | null; page?: number } = {}): boolean {
    if (!this.doc || this.foreignFormat) return false;
    const before = this.doc;
    const after = change(before);
    if (!after || after === before) return false;
    const now = Date.now();
    const merge = opts.coalesce && this.lastCoalesce?.key === opts.coalesce && now - this.lastCoalesce.at < COALESCE_MS;
    if (!merge) {
      this.past = [...this.past.slice(-MAX_HISTORY + 1), { doc: before, pageIndex: this.pageIndex, key: this.selectedKey }];
    }
    this.lastCoalesce = opts.coalesce ? { key: opts.coalesce, at: now } : null;
    this.future = [];
    this.doc = after;
    if (opts.page !== undefined) this.pageIndex = opts.page;
    if (opts.select !== undefined) this.selectedKey = opts.select;
    this.pageIndex = Math.min(this.pageIndex, after.pages.length - 1);
    this.saver?.changed(after);
    return true;
  }

  undo() {
    const entry = this.past.at(-1);
    if (!entry || !this.doc) return;
    this.past = this.past.slice(0, -1);
    this.future = [...this.future, this.stepBack(entry)];
    this.restore(entry);
  }

  redo() {
    const entry = this.future.at(-1);
    if (!entry || !this.doc) return;
    this.future = this.future.slice(0, -1);
    this.past = [...this.past, this.stepBack(entry)];
    this.restore(entry);
  }

  /** Where things are now, to come back to after `entry` is restored. */
  private stepBack(entry: HistoryEntry): HistoryEntry {
    const now: HistoryEntry = { doc: this.doc!, pageIndex: this.pageIndex, key: this.selectedKey };
    if (entry.actions) return { ...now, actions: this.hostActions };
    if (!entry.bindings) return now;
    return { ...now, bindings: Object.fromEntries(Object.keys(entry.bindings).map((k) => [k, this.hostActions.bindings[k] ?? null])) };
  }

  private restore(entry: HistoryEntry) {
    this.lastCoalesce = null;
    this.doc = { ...entry.doc, layoutId: this.doc?.layoutId ?? entry.doc.layoutId, revision: this.doc?.revision ?? entry.doc.revision };
    this.pageIndex = Math.min(entry.pageIndex, this.doc.pages.length - 1);
    this.selectedKey = entry.key;
    this.saver?.changed(this.doc);
    if (entry.actions) {
      this.hostActions = entry.actions;
      void this.saveHostActionsNow(true);
    }
    if (entry.bindings) this.putBindings(entry.bindings);
  }

  /** Changes what several keys do, in one save. */
  private putBindings(changes: Record<string, HostAction | null>) {
    const bindings = { ...this.hostActions.bindings };
    for (const [key, action] of Object.entries(changes)) {
      if (action) bindings[key] = action;
      else delete bindings[key];
    }
    this.hostActions = { ...this.hostActions, bindings };
    this.scheduleHostActionsSave();
  }

  /** An edit of the document together with what keys do: one undo step for both. */
  private applyWithBindings(change: (doc: LayoutDoc) => { doc: LayoutDoc; bindings: Record<string, HostAction | null> } | null, opts: { select?: string | null; page?: number } = {}): boolean {
    let changes: Record<string, HostAction | null> = {};
    const ok = this.apply((doc) => {
      const r = change(doc);
      changes = r?.bindings ?? {};
      return r?.doc ?? null;
    }, opts);
    if (!ok) return false;
    const before = Object.fromEntries(Object.keys(changes).map((k) => [k, this.hostActions.bindings[k] ?? null]));
    this.past = [...this.past.slice(0, -1), { ...this.past.at(-1)!, bindings: before }];
    this.putBindings(changes);
    return true;
  }

  // ---- Building by dragging -----------------------------------------------------------------------------------------

  private gridOf(page: Page): { grid: Grid; ordered: boolean } {
    return { grid: this.screen ? pageGrid(this.screen, page.cols ?? 0, page.rows ?? 0) : { cols: 1, rows: 1 }, ordered: this.pageIsOrdered(page) };
  }

  canDropOnPage(cargo: Cargo, pageId: string): boolean {
    const page = this.doc?.pages.find((p) => p.pageId === pageId);
    if (!page || cargo.tile.targetPageId === pageId) return false;
    if (cargo.from?.pageId === pageId) return true; // Back to its own page: opens it, a drop changes nothing.
    const { grid, ordered } = this.gridOf(page);
    return (page.tiles ?? []).length < MAX_TILES && (ordered || freeCell(page, grid) !== null);
  }

  /** The pointer rests on a page or a folder with something in hand: shows that page. */
  openForDrop(spot: Extract<Spot, { kind: "page" | "folder" }>) {
    const index = this.doc ? findPage(this.doc, spot.pageId) : -1;
    if (index >= 0 && index !== this.pageIndex) this.selectPage(index, { viaFolder: spot.kind === "folder" });
  }

  drop(cargo: Cargo, spot: Spot) {
    if (!this.doc || !this.page) return;
    const target = spot.kind === "page" || spot.kind === "folder" ? findPage(this.doc, spot.pageId) : this.pageIndex;
    if (target < 0) return;
    const at = spot.kind === "cell" ? { col: spot.col, row: spot.row } : spot.kind === "index" ? { index: spot.index } : undefined;
    if (cargo.item) {
      if (spot.kind === "replace") this.replaceTile(spot.keyId, cargo.item);
      else this.insertAction(cargo.item, target, at);
      return;
    }
    if (!cargo.from) return;
    const from = findPage(this.doc, cargo.from.pageId);
    const { keyId } = cargo.from;
    if (from < 0) return;
    if (from !== target) this.moveToPage(from, keyId, target, at);
    else if (spot.kind === "cell") this.moveTo(keyId, spot.col, spot.row);
    else if (spot.kind === "index") this.reorder(keyId, spot.index);
  }

  /** A new page for a folder from the list, with a tile that leads back. */
  private withFolderPage(doc: LayoutDoc, item: PaletteItem): { doc: LayoutDoc; tile: Tile } | null {
    if (!item.newPage) return { doc, tile: item.tile };
    const added = addPage(doc, cutToBytes(this.t("editor.page.new_name", { n: doc.pages.length + 1 }), MAX_TEXT_BYTES));
    const page = added?.doc.pages[added.index];
    if (!added || !page) return null;
    const { grid, ordered } = this.gridOf(page);
    const back = addTile(added.doc, added.index, grid, ordered, undefined, { keyId: "back", kind: "TILE_KIND_FOLDER", iconId: "sym:left" });
    return back && { doc: back.doc, tile: { ...item.tile, targetPageId: page.pageId } };
  }

  private noRoom(page: Page | undefined, item?: PaletteItem) {
    if (item?.newPage && (this.doc?.pages.length ?? 0) >= MAX_PAGES) this.toast(this.t("editor.page.limit", { max: MAX_PAGES }), "error");
    else this.toast(this.t((page?.tiles ?? []).length >= MAX_TILES ? "editor.tile.page_limit" : "editor.tile.page_full"), "error");
  }

  /** Puts an action from the list on a page: where it was dropped, or in the first free place. */
  insertAction(item: PaletteItem, pageIndex = this.pageIndex, at?: Landing): boolean {
    const page = this.doc?.pages[pageIndex];
    if (!page?.pageId) return false;
    const { grid, ordered } = this.gridOf(page);
    let keyId = "";
    const ok = this.applyWithBindings((doc) => {
      const made = this.withFolderPage(doc, item);
      const r = made && insertTile(made.doc, pageIndex, grid, ordered, made.tile, at);
      if (!r) return null;
      keyId = r.keyId;
      return { doc: r.doc, bindings: { [`${page.pageId}/${keyId}`]: item.binding ? cloneJson(item.binding) : null } };
    });
    if (!ok) this.noRoom(page, item);
    else if (pageIndex === this.pageIndex) this.select(keyId);
    else this.movedToast(page, "editor.tile.added_to");
    return ok;
  }

  /** Gives a tile another action. Place and size stay. */
  replaceTile(keyId: string, item: PaletteItem): boolean {
    const page = this.page;
    const old = page?.tiles?.find((t) => t.keyId === keyId);
    if (!page || !old || !isEditable(old)) return false;
    const ok = this.applyWithBindings(
      (doc) => {
        const made = this.withFolderPage(doc, item);
        return made && {
          doc: updateTile(made.doc, this.pageIndex, keyId, () => withPlace({ ...cloneJson(made.tile), keyId }, placeOf(old))),
          bindings: { [`${page.pageId}/${keyId}`]: item.binding ? cloneJson(item.binding) : null },
        };
      },
      { select: keyId },
    );
    if (!ok) this.noRoom(page, item);
    else this.toast(this.t("editor.tile.replaced"), "info", { label: this.t("editor.undo"), run: () => this.undo() });
    return ok;
  }

  /** Moves a tile, and what it does, to another page. */
  moveToPage(from: number, key: string, to: number, at?: Landing): boolean {
    const source = this.doc?.pages[from];
    const target = this.doc?.pages[to];
    if (!source || !target) return false;
    let keyId = "";
    const ok = this.applyWithBindings((doc) => {
      const r = moveToPage(doc, { page: from, keyId: key, ...this.gridOf(source) }, { page: to, ...this.gridOf(target), at });
      if (!r) return null;
      keyId = r.keyId;
      const old = `${source.pageId}/${key}`;
      return { doc: r.doc, bindings: { [`${target.pageId}/${keyId}`]: this.hostActions.bindings[old] ?? null, [old]: null } };
    });
    if (!ok) this.noRoom(target);
    else if (to === this.pageIndex) this.select(keyId);
    else {
      if (this.selectedKey === key) this.selectedKey = null;
      this.movedToast(target);
    }
    return ok;
  }

  private movedToast(page: Page, text: MessageKey = "editor.tile.moved_to") {
    const name = page.name || this.t("editor.page.unnamed");
    this.toast(this.t(text, { name }), "info", { label: this.t("editor.undo"), run: () => this.undo() });
  }

  selectPage(index: number, opts: { viaFolder?: boolean; dir?: "left" | "right" | "up" | "down" } = {}) {
    if (!this.doc || index < 0 || index >= this.doc.pages.length) return;
    if (index !== this.pageIndex) {
      this.navDir = opts.dir ?? (opts.viaFolder ? "left" : index > this.pageIndex ? "left" : "right");
      this.navSeq += 1;
    }
    if (opts.viaFolder) this.trail = [...this.trail, this.pageIndex];
    else this.trail = [];
    this.pageIndex = index;
    this.selectedKey = null;
    this.ringPage = 0;
  }

  /** Opens a folder tile's page in the preview, or goes back for a Back tile. */
  openFolder(tile: Tile) {
    if (!this.doc) return;
    if (tile.targetPageId) {
      const i = findPage(this.doc, tile.targetPageId);
      if (i >= 0) this.selectPage(i, { viaFolder: true });
    } else this.goBack();
  }

  goBack() {
    const prev = this.trail.at(-1);
    if (prev === undefined) return;
    this.navDir = "right";
    this.navSeq += 1;
    this.trail = this.trail.slice(0, -1);
    this.pageIndex = prev;
    this.selectedKey = null;
    this.ringPage = 0;
  }

  select(key: string | null) {
    if (key !== this.selectedKey) this.showOnState = false;
    this.selectedKey = key;
    if (key && this.mode === "ring" && this.screen && this.page) {
      // Show the ring page that holds the tile.
      const index = (this.page.tiles ?? []).findIndex((t) => t.keyId === key);
      const per = this.ringPerPage();
      if (per && index >= 0) this.ringPage = Math.floor(index / per);
    }
  }

  ringPerPage(): number {
    if (!this.screen) return 0;
    const d = Math.min(this.screen.width, this.screen.height);
    const pad = this.screen.screenClass === "large" ? 20 : this.screen.screenClass === "medium" ? 12 : 8;
    const size = Math.trunc((d * 11) / 60);
    const r = Math.trunc(d / 2) - pad - Math.trunc(size / 2);
    return Math.min(12, Math.max(1, Math.trunc(Math.fround(Math.fround(Math.fround(6.2831853) * r) / Math.fround(size * Math.fround(1.2))))));
  }

  addTile(place?: Place): boolean {
    const page = this.page;
    if (!page) return false;
    let result: ReturnType<typeof addTile> = null;
    const ok = this.apply((doc) => {
      result = addTile(doc, this.pageIndex, this.grid, this.ordered, place);
      return result?.doc ?? null;
    });
    if (!ok || !result) {
      this.toast(this.t((page.tiles ?? []).length >= 64 ? "editor.tile.page_limit" : "editor.tile.page_full"), "error");
      return false;
    }
    this.select((result as { keyId: string }).keyId);
    return true;
  }

  deleteSelected() {
    const key = this.selectedKey;
    const tile = this.selectedTile;
    if (!key || !tile) return;
    const index = (this.page?.tiles ?? []).findIndex((t) => t.keyId === key);
    if (this.apply((doc) => deleteTile(doc, this.pageIndex, key, this.grid, this.ordered), { select: null })) {
      const next = this.page?.tiles?.[Math.min(index, (this.page?.tiles?.length ?? 1) - 1)];
      if (this.ordered && next?.keyId) this.selectedKey = next.keyId;
      this.toast(this.t("editor.tile.deleted"), "info", { label: this.t("editor.undo"), run: () => this.undo() });
    }
  }

  copySelected() {
    if (this.selectedTile) {
      this.clipboard = cloneJson(this.selectedTile);
      this.toast(this.t("editor.tile.copied"));
    }
  }

  cutSelected() {
    if (!this.selectedTile) return;
    this.clipboard = cloneJson(this.selectedTile);
    this.deleteSelected();
  }

  paste(at?: Place) {
    if (!this.clipboard || !this.page) return;
    const tpl = this.clipboard;
    let result: ReturnType<typeof addTile> = null;
    const sel = this.selectedTile;
    // Next to the selected tile if there is room, else the first free cell.
    let spot = at;
    if (!spot && sel && !this.ordered) {
      const p = placeOf(sel);
      const size = placeOf(tpl);
      const candidates = [
        { ...size, col: p.col + p.colSpan, row: p.row },
        { ...size, col: p.col, row: p.row + p.rowSpan },
      ];
      spot = candidates.find((c) => c.col + c.colSpan <= this.grid.cols && c.row + c.rowSpan <= this.grid.rows && !(this.page?.tiles ?? []).some((t) => {
        const q = placeOf(t);
        return c.col < q.col + q.colSpan && q.col < c.col + c.colSpan && c.row < q.row + q.rowSpan && q.row < c.row + c.rowSpan;
      }));
    }
    const ok = this.apply((doc) => {
      result = addTile(doc, this.pageIndex, this.grid, this.ordered, spot, tpl);
      return result?.doc ?? null;
    });
    if (ok && result) this.select((result as { keyId: string }).keyId);
    else this.toast(this.t("editor.tile.page_full"), "error");
  }

  duplicateSelected() {
    if (!this.selectedTile) return;
    const saved = this.clipboard;
    this.clipboard = cloneJson(this.selectedTile);
    this.paste();
    this.clipboard = saved;
  }

  /** Keyboard move: one cell on grids (the tiles there make way), one place in the list otherwise. */
  moveSelected(dc: number, dr: number) {
    const tile = this.selectedTile;
    const key = this.selectedKey;
    if (!tile || !key) return;
    if (this.ordered) {
      const index = (this.page?.tiles ?? []).findIndex((t) => t.keyId === key);
      this.apply((doc) => reorderTile(doc, this.pageIndex, key, index + (dc || dr), this.grid));
      this.select(key);
      return;
    }
    const p = placeOf(tile);
    this.apply((doc) => moveTile(doc, this.pageIndex, key, p.col + dc, p.row + dr, this.grid));
  }

  moveTo(key: string, col: number, row: number): boolean {
    return this.apply((doc) => moveTile(doc, this.pageIndex, key, col, row, this.grid), { select: key });
  }

  reorder(key: string, index: number): boolean {
    const ok = this.apply((doc) => reorderTile(doc, this.pageIndex, key, index, this.grid), { select: key });
    if (ok) this.select(key);
    return ok;
  }

  resize(key: string, colSpan: number, rowSpan: number): boolean {
    return this.apply((doc) => resizeTile(doc, this.pageIndex, key, colSpan, rowSpan, this.grid), { select: key });
  }

  firstFree(): Place | null {
    return this.page ? freeCell(this.page, this.grid) : null;
  }

  isEditable(tile: Tile): boolean {
    return isEditable(tile);
  }

  // ---- Pages ----------------------------------------------------------------------------------------------------

  addPage() {
    let index = -1;
    const name = this.t("editor.page.new_name", { n: (this.doc?.pages.length ?? 0) + 1 });
    const ok = this.apply((doc) => {
      const r = addPage(doc, name, this.pageIndex);
      if (r) index = r.index;
      return r?.doc ?? null;
    });
    if (ok) this.selectPage(index);
    else this.toast(this.t("editor.page.limit", { max: 32 }), "error");
  }

  duplicatePage(index: number) {
    const page = this.doc?.pages[index];
    if (!page) return;
    let at = -1;
    const ok = this.apply((doc) => {
      const r = duplicatePage(doc, index, cutToBytes(this.t("editor.page.copy_name", { name: page.name ?? "" }), MAX_TEXT_BYTES));
      if (r) at = r.index;
      return r?.doc ?? null;
    });
    if (ok) this.selectPage(at);
    else this.toast(this.t("editor.page.limit", { max: 32 }), "error");
  }

  deletePage(index: number) {
    if (this.apply((doc) => deletePage(doc, index), { select: null, page: Math.max(0, index - 1) })) {
      this.trail = [];
      this.toast(this.t("editor.page.deleted"), "info", { label: this.t("editor.undo"), run: () => this.undo() });
    }
  }

  movePage(from: number, to: number) {
    if (this.apply((doc) => movePage(doc, from, to))) {
      if (this.pageIndex === from) this.pageIndex = to;
      else if (from < this.pageIndex && to >= this.pageIndex) this.pageIndex--;
      else if (from > this.pageIndex && to <= this.pageIndex) this.pageIndex++;
    }
  }

  pageIsOrdered(page: Page): boolean {
    return this.screen ? isOrdered(page, autoMode(this.screen)) : false;
  }

  // ---- Icons ----------------------------------------------------------------------------------------------------

  /** Uploads an icon file and returns its id. */
  async putIcon(file: Uint8Array): Promise<string | null> {
    try {
      const { iconId } = await this.bridge.request("icon.put", { data: toBase64(file) });
      this.cacheIcon(iconId, file);
      return iconId;
    } catch (e) {
      this.toast(this.errorText(e), "error");
      return null;
    }
  }

  /** A URL for an uploaded icon (fetched once through icon.get), or "" while it is not there. */
  iconUrl(iconId: string | undefined): string {
    if (!iconId || !UPLOADED_ICON.test(iconId)) return "";
    const url = this.iconUrls[iconId];
    if (url !== undefined) return url;
    if (!this.iconRequests.has(iconId)) {
      this.iconRequests.add(iconId);
      void this.bridge
        .request("icon.get", { iconId })
        .then(({ data }) => this.cacheIcon(iconId, fromBase64(data)))
        .catch(() => {
          this.iconUrls = { ...this.iconUrls, [iconId]: "missing" };
          this.retryMissingIcons();
        });
    }
    return "";
  }

  /**
   * Asks again for the icons the app did not have. A pull stores them one by one after `layout.changed`, and no event
   * says so (docs/EDITOR.md): so after 1, 2, 4, 8 and 16 s, starting over with each new layout or sync state.
   */
  private retryMissingIcons(startOver = false) {
    if (startOver) {
      clearTimeout(this.iconRetry);
      this.iconRetry = undefined;
      this.iconRetries = 0;
    }
    if (this.iconRetry !== undefined || this.iconRetries >= 5) return;
    if (!Object.values(this.iconUrls).includes("missing")) return;
    this.iconRetry = setTimeout(() => {
      this.iconRetry = undefined;
      this.iconRetries++;
      const missing = Object.keys(this.iconUrls).filter((id) => this.iconUrls[id] === "missing");
      for (const id of missing) this.iconRequests.delete(id);
      this.iconUrls = Object.fromEntries(Object.entries(this.iconUrls).filter(([, url]) => url !== "missing"));
    }, 1000 * 2 ** this.iconRetries);
  }

  iconSize(iconId: string | undefined): { w: number; h: number } | null {
    if (!iconId) return null;
    const dims = this.iconDims[iconId];
    return dims ?? null;
  }

  iconDims = $state<Record<string, { w: number; h: number }>>({});

  private cacheIcon(iconId: string, file: Uint8Array) {
    const img = decodeIcon(file);
    if (typeof img === "string") {
      this.iconUrls = { ...this.iconUrls, [iconId]: "missing" };
      return;
    }
    const canvas = document.createElement("canvas");
    canvas.width = img.width;
    canvas.height = img.height;
    const ctx = canvas.getContext("2d");
    if (!ctx) return;
    ctx.putImageData(new ImageData(toRgba(img) as Uint8ClampedArray<ArrayBuffer>, img.width, img.height), 0, 0);
    this.iconUrls = { ...this.iconUrls, [iconId]: canvas.toDataURL("image/png") };
    this.iconDims = { ...this.iconDims, [iconId]: { w: img.width, h: img.height } };
  }

  // ---- Host actions & per-app auto-switch (Phase 4, D-030 / D-034) --------------------------------------------------

  hostBinding(pageId: string, keyId: string): HostAction | null {
    return this.hostActions.bindings[`${pageId}/${keyId}`] ?? null;
  }

  setHostBinding(pageId: string, keyId: string, action: HostAction | null) {
    const key = `${pageId}/${keyId}`;
    const bindings = { ...this.hostActions.bindings };
    if (action) bindings[key] = action;
    else delete bindings[key];
    this.hostActions = { ...this.hostActions, bindings };
    this.scheduleHostActionsSave();
  }

  pageAppRule(pageId: string): AppRule | null {
    return this.hostActions.appRules.find((r) => r.pageId === pageId) ?? null;
  }

  setPageAppRule(pageId: string, app: string, appName = "", enabled = true) {
    const trimmed = app.trim();
    const rest = this.hostActions.appRules.filter((r) => r.pageId !== pageId);
    const nextRules = trimmed
      ? [...rest, { id: `rule-${pageId}`, app: trimmed, ...(appName.trim() ? { appName: appName.trim() } : {}), pageId, enabled }]
      : rest;
    this.hostActions = { ...this.hostActions, appRules: nextRules };
    this.scheduleHostActionsSave();
  }

  setAutoSwitchEnabled(enabled: boolean) {
    this.hostActions = { ...this.hostActions, autoSwitchEnabled: enabled };
    this.scheduleHostActionsSave();
  }

  isCommandApproved(command: string, workingDir = ""): boolean {
    if (!command.trim()) return false;
    return this.approvedHashes.includes(commandHash(command, workingDir));
  }

  async approveCommand(command: string, workingDir = ""): Promise<boolean> {
    if (!command.trim()) return false;
    try {
      const res = await this.bridge.request("actions.approve", workingDir ? { command, workingDir } : { command });
      this.approvedHashes = res.approvedHashes;
      this.toast(this.t("editor.host.approved_toast"));
      return true;
    } catch (e) {
      this.toast(this.errorText(e), "error");
      return false;
    }
  }

  async revokeCommand(command: string, workingDir = ""): Promise<void> {
    const hash = commandHash(command, workingDir);
    try {
      const res = await this.bridge.request("actions.revoke", { hash });
      this.approvedHashes = res.approvedHashes;
      this.toast(this.t("editor.host.revoked_toast"));
    } catch (e) {
      this.toast(this.errorText(e), "error");
    }
  }

  /** Asks for, gives or takes back the approval to open an application. Null from a host that knows no approval. */
  async appApproval(
    method: "apps.approval" | "apps.approve" | "apps.revoke",
    app: string,
  ): Promise<{ needed: boolean; approved: boolean } | null> {
    try {
      return await this.bridge.request(method, { app });
    } catch (e) {
      if (method !== "apps.approval") this.toast(this.errorText(e), "error");
      return null;
    }
  }

  async testHostAction(pageId: string, keyId: string): Promise<void> {
    if (!this.deviceId) return;
    await this.saveHostActionsNow();
    try {
      const res = await this.bridge.request("actions.test", { deviceId: this.deviceId, pageId, keyId });
      if (res.ok) {
        this.toast(this.t("editor.host.test_ok"));
      } else if (res.error === "not_approved") {
        this.toast(this.t("editor.host.test_not_approved"), "error");
      } else {
        this.toast(this.t("editor.host.test_failed"), "error");
      }
    } catch (e) {
      this.toast(this.errorText(e), "error");
    }
  }

  private scheduleHostActionsSave() {
    clearTimeout(this.hostSaveTimer);
    this.hostSaveTimer = setTimeout(() => void this.saveHostActionsNow(), 250);
  }

  /** `report`: tell when the computer does not take them. While someone types an address that is normal. */
  async saveHostActionsNow(report = false): Promise<void> {
    clearTimeout(this.hostSaveTimer);
    this.hostSaveTimer = undefined;
    const deviceId = this.deviceId;
    if (!deviceId) return;
    // Strip incomplete draft entries before sending to the strict host validator.
    const cleanBindings: Record<string, HostAction> = {};
    for (const [k, v] of Object.entries(this.hostActions.bindings)) {
      if (this.isHostActionValid(v)) cleanBindings[k] = v;
    }
    const cleanRules = this.hostActions.appRules.filter((r) => r.app.trim().length > 0);
    const config: HostActionsConfig = {
      format: 1,
      bindings: cleanBindings,
      appRules: cleanRules,
      autoSwitchEnabled: this.hostActions.autoSwitchEnabled,
    };
    try {
      const res = await this.bridge.request("actions.save", { deviceId, config });
      if (this.deviceId === deviceId) this.approvedHashes = res.approvedHashes;
    } catch (e) {
      // Keep local edits; user can complete invalid fields (e.g. half-typed URL).
      if (report) this.toast(this.errorText(e), "error");
    }
  }

  private isStepValid(s: import("../bridge/types").HostStep): boolean {
    if (s.type === "openApp") return s.app.trim().length > 0;
    if (s.type === "openUrl") {
      try {
        const u = new URL(s.url.trim());
        return !["file:", "javascript:", "data:", "vbscript:"].includes(u.protocol);
      } catch {
        return false;
      }
    }
    if (s.type === "shell") return s.command.trim().length > 0;
    if (s.type === "switchPage") return s.pageId.trim().length > 0;
    if (s.type === "delay") return s.ms >= 10 && s.ms <= 30_000;
    return false;
  }

  private isHostActionValid(a: HostAction): boolean {
    switch (a.kind) {
      case "openApp":
        return a.app.trim().length > 0;
      case "openUrl":
        try {
          const u = new URL(a.url.trim());
          return !["file:", "javascript:", "data:", "vbscript:"].includes(u.protocol);
        } catch {
          return false;
        }
      case "shell":
        return a.command.trim().length > 0;
      case "switchPage":
        return a.pageId.trim().length > 0;
      case "multi":
        return a.steps.every((s) => this.isStepValid(s));
      case "toggle":
        return a.onSteps.every((s) => this.isStepValid(s)) && a.offSteps.every((s) => this.isStepValid(s));
      case "widget":
        return ["clock", "cpu", "memory", "volume", "shell"].includes(a.source) && a.intervalSec >= 1 && a.intervalSec <= 3600;
      case "encoder":
        return a.mode === "volume" || a.mode === "shell";
      case "plugin":
        return a.pluginId.trim().length > 0 && a.actionId.trim().length > 0;
    }
  }

  // ---- Plugins (Phase 5) --------------------------------------------------------------------------------------------

  async refreshPlugins(): Promise<void> {
    try {
      const res = await this.bridge.request("plugins.list", {});
      this.plugins = res.plugins;
      this.pluginsConnected = res.connected;
      this.pluginProblem = res.problem ?? null;
    } catch {
      // Older host without plugin server.
    }
  }

  /** What to say while there are no plugins. */
  get pluginHint(): string {
    return this.t(this.pluginProblem ? `editor.plugins.problem.${this.pluginProblem}` : "editor.plugins.empty_hint");
  }

  async getPluginSettings(pluginId: string): Promise<Record<string, unknown>> {
    try {
      return (await this.bridge.request("plugins.getSettings", { pluginId })).settings;
    } catch {
      return {};
    }
  }

  async savePluginSettings(pluginId: string, settings: Record<string, unknown>, quiet = false): Promise<boolean> {
    try {
      await this.bridge.request("plugins.saveSettings", { pluginId, settings });
      if (!quiet) this.toast(this.t("editor.plugins.saved"));
      return true;
    } catch (e) {
      this.toast(this.errorText(e), "error");
      return false;
    }
  }

  // ---- Messages ----------------------------------------------------------------------------------------------

  toast(text: string, kind: Toast["kind"] = "info", action?: Toast["action"]) {
    const id = ++this.toastId;
    this.toasts = [...this.toasts.slice(-2), { id, text, kind, action }];
    setTimeout(() => this.dismiss(id), kind === "error" ? 7000 : 4500);
  }

  dismiss(id: number) {
    this.toasts = this.toasts.filter((t) => t.id !== id);
  }

  errorText(e: unknown): string {
    const code = e instanceof BridgeError ? e.code : "generic";
    // Without a problem of its own to show, the editor passes on what the app found.
    if (e instanceof BridgeError && code === "invalid_layout" && e.detail && !this.blocked)
      return this.t("editor.error.invalid_layout_detail", { detail: e.detail });
    const key = `editor.error.${code}` as MessageKey;
    return key in CATALOGS.en ? this.t(key) : this.t("editor.error.generic");
  }
}
