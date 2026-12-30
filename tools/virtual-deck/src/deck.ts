// The device side of the DeckPult protocol (docs/LINK.md): one deck state shared by any number of links, each with its
// own session (seq from 1, HelloAck, staged layout). Transports: Wi-Fi (encrypted WebSocket, see link/wifi-client.ts)
// and USB (framed byte stream, see attachUsb). Browser-safe: no Node imports.
import { create, fromBinary, toBinary } from "@bufbuild/protobuf";
import {
  type Envelope,
  EnvelopeSchema,
  ErrorCode,
  EncoderEventSchema,
  ErrorSchema,
  FirmwareProblem,
  FirmwareState,
  FirmwareStatusSchema,
  type HelloAck,
  type HidAction,
  IconChunkSchema,
  KeyEventSchema,
  type LayoutBegin,
  LayoutPageSchema,
  LayoutStateSchema,
  type Page,
  PageTransition,
  PongSchema,
  PressType,
  ProtocolVersion,
  type Question,
  QuestionAction,
  QuestionAnswerSchema,
  SwipeAction,
  SwipeDirection,
  type Tile,
  TileKind,
  Transport,
  type WifiConfig,
  WifiState,
  WifiStatusSchema,
} from "./gen/deckpult_pb.js";
import { type BoardProfile, FIRMWARE_VERSION, type HelloOptions, helloFromBoard } from "./board.js";
import { FirmwareReceiver } from "./firmware.js";
import { encodeUsbFrame, UsbFrameReader } from "./link/usb.js";
import { type LinkTiming, linkTiming } from "./link/timing.js";
import { WifiClient } from "./link/wifi-client.js";
import { WIFI_PATH } from "./link/wifi.js";
import { checkIcon, ICON_CHUNK_BYTES, isUploadedIconId, MAX_ICON_BYTES } from "./icon.js";

export type Body = Envelope["body"];

export interface Layout {
  layoutId: string;
  revision: number;
  startPageId: string;
  rotation: number; // 0, 90, 180 or 270: how far the deck is turned clockwise
  wallpaper?: string;
  transition?: PageTransition;
  pages: Page[];
}

/** What the tile shows right now: the layout's values, the toggle's "on" state and the host's TileUpdates combined. */
export interface TileView {
  tile: Tile;
  label: string;
  iconId: string;
  bgColor: number;
  valueText: string;
  progress: number; // < 0 = hidden
  on: boolean;
  /** Dials: the layer a tap chose, 0..2. */
  layer: number;
}

/** A HID action list the device ran locally (it would go out over USB/BLE HID on a real board). */
export interface HidRecord {
  pageId: string;
  keyId: string;
  actions: HidAction[];
  delaysMs: number[];
}

export interface Settings {
  brightness?: number;
  sleepAfterS?: number;
  screensaver?: string;
  hostSwitchMode?: string;
  language?: string;
  light?: boolean;
}

/** Live values set by TileUpdate; undefined = not set, use the layout's value. */
export interface TileLive {
  label?: string;
  iconId?: string;
  bgColor?: number;
  valueText?: string;
  progress?: number;
  on: boolean;
  layer?: number;
}

/** What a transport gives a link: a way to send one encoded Envelope and to end the link. */
export interface LinkPort {
  send(envelope: Uint8Array): void;
  /** Ends the link (Wi-Fi: closes the connection). For USB the port stays; only the session ends. */
  close(): void;
}

/** One link of the deck to a host, with its own session. */
export class DeckLink {
  /** Our last seq on this link (0 = nothing sent yet). */
  seq = 0;
  lastReceivedSeq = 0;
  /** Last `ack` the host sent on this link, i.e. the last of our seqs it has seen. */
  hostAck = 0;
  helloAck: HelloAck | undefined;
  /** HelloAck carried another protocol version: only rule 2 and Firmware messages are exchanged (rule 4). */
  mismatch = false;
  /** USB: false until the host opens a session with an Envelope of seq 1. Wi-Fi: true from the start. */
  started: boolean;
  closed = false;
  /** @internal */ staged: { begin: LayoutBegin; pages: (Page | undefined)[] } | undefined;
  /** @internal */ committed = false;
  /** @internal */ pendingIcons = new Map<string, { data: Uint8Array; received: number }>();
  /** @internal */ idleTimer: ReturnType<typeof setTimeout> | undefined;
  /** @internal */ onHelloAck: (() => void) | undefined;

  constructor(
    readonly transport: Transport,
    readonly port: LinkPort,
  ) {
    this.started = transport !== Transport.USB;
  }

  /** The link carries the full protocol: session started, HelloAck with our protocol version received. */
  get ready(): boolean {
    return !this.closed && this.started && this.helloAck !== undefined && !this.mismatch;
  }
}

/** What attachUsb returns: feed it the bytes from the host; it writes frames and log lines through `write`. */
export interface UsbAttachment {
  readonly link: DeckLink;
  /** Bytes from the host, in any chunks. */
  push(chunk: Uint8Array): void;
  /** The cable is gone: ends the session for good. */
  detach(): void;
}

export interface DeckOptions extends HelloOptions {
  board: BoardProfile;
  /** The deck takes updates signed with this key (public, 65 bytes) over USB. Without it, it takes none. */
  firmwareKey?: Uint8Array;
  /** A new firmware does not work: the deck restarts into the one before. */
  firmwareGoesBack?: boolean;
  /** Wi-Fi: the deck's 32-byte link key. Never logged. */
  linkKey?: Uint8Array;
  /** Wi-Fi: plain envelopes without encryption, a test mode refused for anything but loopback URLs. */
  insecure?: boolean;
  /** The deck cannot act as a keyboard (web deck, D-090): keys of HID tiles and swipes go to the host, which types them. */
  hostKeys?: boolean;
  /**
   * The pages are only borrowed from the host: every link begins as if there were none, so the host sends them again.
   * Otherwise a page left open for days would hand its old layout back, over what was edited since (web deck, D-091).
   */
  borrowsLayout?: boolean;
  /** Bytes of icons the deck can store; more answers STORAGE_FULL. Default: no limit. */
  iconSpace?: number;
  /** WebSocket constructor; defaults to the global one (browsers, Node >= 22). */
  webSocket?: typeof WebSocket;
  /** After a WifiConfig over USB, join the host at host_address:port like a real board (no mDNS here). */
  autoWifi?: boolean;
  /** Shorter timings for tests; defaults are docs/LINK.md's. */
  timing?: Partial<LinkTiming>;
  /** Called for every envelope sent ("out") or received ("in"), e.g. for logging. Contains secrets: see redact(). */
  onEnvelope?: (direction: "in" | "out", envelope: Envelope, transport: Transport) => void;
  /** A link ended, for whatever reason. */
  onLinkLost?: () => void;
  /** Log lines like a board's (never with passwords or keys). On USB they are also written into the stream. */
  onLog?: (line: string) => void;
}

const RULE_2 = new Set<Body["case"]>(["hello", "helloAck", "ping", "pong", "error"]);
const FIRMWARE = new Set<Body["case"]>(["firmwareBegin", "firmwareChunk", "firmwareFinish"]);

/** What a swipe does on the current page: `pageId` is the page it leads to. */
export interface SwipeEffect {
  action: SwipeAction;
  pageId?: string;
}

/** Key ids of swipes that press keys, for a deck whose host types them. The same names as in the firmware. */
const SWIPE_KEYS: Partial<Record<SwipeDirection, string>> = {
  [SwipeDirection.LEFT]: "swipe_left",
  [SwipeDirection.RIGHT]: "swipe_right",
  [SwipeDirection.UP]: "swipe_up",
  [SwipeDirection.DOWN]: "swipe_down",
};

/** Reserved page id of the side strips' messages (docs/ARCHITECTURE.md, "Side strips"). */
export const SIDE_PAGE = "@side";
/** Reserved page id of the weather panel (docs/ARCHITECTURE.md, "Panels"). */
export const WEATHER_PAGE = "@weather";
const WEATHER_KEYS = new Set(["now", "text", "feel", "h1", "h2", "h3", "h4", "h5", "tomorrow", "time"]);

export class VirtualDeck {
  /** What the strips beside the grid show; volume < 0 = none. */
  readonly side = { volume: -1, muted: false, media: "", mediaHost: false };
  /** The weather report last received, by field. */
  readonly weather = new Map<string, { label: string; value: string; icon: string }>();
  layout: Layout | undefined;
  /** Of the running firmware; an update changes it. */
  firmwareVersion: string;
  currentPageId = "";
  settings: Settings = {};
  /** False after the host's ScreenPower { on: false }, until ScreenPower { on: true }. */
  screenOn = true;
  /** The host's question (D-071), and whether an answer to it was sent: only "back" works then. */
  question: Question | undefined;
  questionWaiting = false;
  readonly icons = new Map<string, Uint8Array>();
  readonly hidLog: HidRecord[] = [];
  readonly received: Envelope[] = [];
  readonly sent: Envelope[] = [];
  readonly links: DeckLink[] = [];
  /** The Wi-Fi set-up last received by WifiConfig (kept in memory only). Contains the password and link key. */
  wifiConfig: WifiConfig | undefined;

  private readonly firmware: FirmwareReceiver | undefined;
  private live = new Map<string, TileLive>();
  private openedFrom: string[] = []; // pages to go back to, newest last
  private readonly timing: LinkTiming;
  private readonly started = Date.now();
  private readonly usbSinks = new Map<DeckLink, (bytes: Uint8Array) => void>();
  private wifiClients = new Set<WifiClient>();
  private wifiPhase: "off" | "connecting" | "searching" = "off";
  private reportedWifi: WifiState | undefined;
  private autoWifiTimer: ReturnType<typeof setTimeout> | undefined;
  private autoWifiClient: WifiClient | undefined;
  private autoWifiDelay = 0;

  constructor(private readonly options: DeckOptions) {
    this.timing = linkTiming(options.timing);
    this.firmwareVersion = options.firmwareVersion ?? FIRMWARE_VERSION;
    this.firmware = options.firmwareKey && new FirmwareReceiver(options.firmwareKey);
    // Fail early on a bad board, slot or device id.
    helloFromBoard(options.board, options);
  }

  get deviceId(): string {
    return helloFromBoard(this.options.board, this.options).deviceId;
  }

  /** The link everything is sent on: USB, then Bluetooth, then Wi-Fi, among links with a completed handshake. */
  get bestLink(): DeckLink | undefined {
    return this.links.filter((l) => l.ready).sort((a, b) => a.transport - b.transport)[0];
  }

  get connected(): boolean {
    return this.bestLink !== undefined;
  }

  /** HelloAck of the best link (or of any live link, e.g. one with a protocol mismatch). */
  get helloAck(): HelloAck | undefined {
    return (this.bestLink ?? this.links.find((l) => !l.closed && l.helloAck))?.helloAck;
  }

  /** Last `ack` from the host on the best link. */
  get hostAck(): number {
    return this.bestLink?.hostAck ?? 0;
  }

  /** The Wi-Fi state the deck reports in WifiStatus. */
  get wifiState(): WifiState {
    if (this.links.some((l) => l.transport === Transport.WIFI && l.ready)) return WifiState.CONNECTED;
    if (this.wifiPhase === "connecting") return WifiState.CONNECTING;
    if (this.wifiPhase === "searching") return WifiState.SEARCHING_HOST;
    return WifiState.OFF;
  }

  /**
   * Opens a Wi-Fi link to `url` (the host's WebSocket server, path /deck) and resolves with its HelloAck. Uses the
   * link key from the options, or the insecure test mode on loopback URLs.
   */
  connect(url: string, timeoutMs = 5000): Promise<HelloAck> {
    return new Promise((resolve, reject) => {
      let link: DeckLink | undefined;
      let settled = false;
      const settle = (error?: Error) => {
        if (settled) return;
        settled = true;
        clearTimeout(timer);
        if (error) reject(error);
        else resolve(link!.helloAck!);
      };
      const client = new WifiClient(
        url,
        { deviceId: this.deviceId, linkKey: this.options.linkKey, insecure: this.options.insecure, webSocket: this.options.webSocket },
        {
          open: () => {
            link = this.openLink(Transport.WIFI, { send: (e) => client.send(e), close: () => client.close() });
            link.onHelloAck = () => settle();
          },
          envelope: (bytes) => link && this.receiveOn(link, bytes),
          closed: (reason) => {
            this.wifiClients.delete(client);
            if (link) this.linkLost(link);
            settle(new Error(reason));
          },
        },
      );
      this.wifiClients.add(client);
      const timer = setTimeout(() => {
        settle(new Error(`no HelloAck from ${url} within ${timeoutMs} ms`));
        client.close("no HelloAck in time");
      }, timeoutMs);
    });
  }

  /**
   * Puts the deck behind a USB serial stream. `write` receives frames and log lines, mixed as a real board sends them.
   * The deck stays silent on the data side until the host sends an Envelope with seq 1 (docs/LINK.md, "Opening").
   */
  attachUsb(write: (bytes: Uint8Array) => void): UsbAttachment {
    const link = this.openLink(Transport.USB, { send: (e) => write(encodeUsbFrame(e)), close: () => {} });
    this.usbSinks.set(link, write);
    const reader = new UsbFrameReader({ envelope: (bytes) => this.receiveOn(link, bytes) }); // log text from the host is ignored
    return {
      link,
      push: (chunk) => reader.push(chunk),
      detach: () => {
        this.usbSinks.delete(link);
        this.linkLost(link);
      },
    };
  }

  /** Registers a link over any transport. Wi-Fi/Bluetooth links send Hello at once; USB waits for the host. */
  openLink(transport: Transport, port: LinkPort): DeckLink {
    const link = new DeckLink(transport, port);
    this.links.push(link);
    if (link.started) this.startSession(link);
    return link;
  }

  /** One encoded Envelope arrived on `link` (already de-framed or decrypted). */
  receiveOn(link: DeckLink, bytes: Uint8Array): void {
    if (link.closed) return;
    let envelope: Envelope;
    try {
      envelope = fromBinary(EnvelopeSchema, bytes);
    } catch {
      if (link.started) this.fail(link, ErrorCode.UNEXPECTED_MESSAGE, "cannot decode Envelope", 0);
      return;
    }
    if (link.transport === Transport.USB && envelope.seq === 1) {
      // The host (re)opens the session: answer Hello (not Pong) and forget the old session.
      this.received.push(envelope);
      this.options.onEnvelope?.("in", envelope, link.transport);
      this.resetSession(link);
      link.lastReceivedSeq = 1;
      link.hostAck = envelope.ack;
      this.startSession(link);
      return;
    }
    if (!link.started) return; // USB before the host opened a session: nothing to answer
    link.lastReceivedSeq = envelope.seq;
    link.hostAck = envelope.ack;
    this.touch(link);
    this.received.push(envelope);
    this.options.onEnvelope?.("in", envelope, link.transport);
    this.handle(link, envelope);
  }

  /** The transport under `link` is gone. */
  linkLost(link: DeckLink): void {
    if (link.closed) return;
    const wasBest = link === this.bestLink;
    this.resetSession(link);
    link.closed = true;
    this.links.splice(this.links.indexOf(link), 1);
    this.log(`link ${transportName(link.transport)} lost`);
    this.reportWifi();
    if (!this.bestLink) this.question = undefined;
    if (wasBest && this.bestLink) this.sendLayoutState(this.bestLink);
    this.options.onLinkLost?.();
  }

  /** Ends every link and stops joining Wi-Fi. */
  async close(): Promise<void> {
    await Promise.all([...this.wifiClients].map((c) => c.flush())); // presses still being encrypted go out first
    this.stopAutoWifi();
    for (const client of [...this.wifiClients]) client.close();
    for (const link of [...this.links]) {
      link.port.close();
      this.linkLost(link);
    }
  }

  /** Simulates a press of a tile on the current page. Throws if the tile does not exist. */
  press(keyId: string, options: { long?: boolean } = {}): void {
    const pageId = this.currentPageId;
    const view = this.tile(pageId, keyId);
    if (!view) throw new Error(`no tile "${keyId}" on page "${pageId || "(none)"}"`);
    const { tile } = view;

    if (tile.kind === TileKind.HID && !this.options.hostKeys) {
      this.hidLog.push({ pageId, keyId, actions: tile.hidActions, delaysMs: tile.delaysMs });
      return;
    }
    if (tile.kind === TileKind.FOLDER) {
      if (!tile.targetPageId) {
        this.currentPageId = this.openedFrom.pop() ?? pageId; // "back"
        return;
      }
      if (!this.page(tile.targetPageId)) throw new Error(`folder "${keyId}" points to unknown page "${tile.targetPageId}"`);
      this.openedFrom.push(pageId);
      this.currentPageId = tile.targetPageId;
      return;
    }
    if (tile.kind === TileKind.TOGGLE && isHidToggle(tile) && !this.options.hostKeys) {
      // Switching on runs Tile.hid_actions, switching off runs ToggleOn.hid_actions; the device flips the state.
      const live = this.liveState(pageId, keyId);
      const source = live.on ? tile.toggleOn : tile;
      this.hidLog.push({ pageId, keyId, actions: source?.hidActions ?? [], delaysMs: source?.delaysMs ?? [] });
      live.on = !live.on;
      return;
    }
    // Everything else (host tiles, host toggles, widgets, encoders) is handled by the host, on the best link.
    this.sendKey(pageId, keyId, options.long);
  }

  private sendKey(pageId: string, keyId: string, long = false): void {
    const link = this.bestLink;
    if (!link) {
      this.log(`press ${keyId}: no computer connected`);
      return;
    }
    const presses = long
      ? [PressType.DOWN, PressType.LONG, PressType.UP]
      : [PressType.DOWN, PressType.UP];
    for (const press of presses) this.sendOn(link, { case: "keyEvent", value: create(KeyEventSchema, { pageId, keyId, press }) });
  }

  /** Turns a dial by `delta` steps; with `pressed` it is a tap, which goes to its next layer. */
  turn(keyId: string, delta: number, pressed = false): void {
    const pageId = this.currentPageId;
    if (this.tile(pageId, keyId)?.tile.kind !== TileKind.ENCODER) throw new Error(`no dial "${keyId}" on page "${pageId}"`);
    const live = this.liveState(pageId, keyId);
    if (pressed) live.layer = ((live.layer ?? 0) + 1) % 3;
    const value = create(EncoderEventSchema, { pageId, encoderId: keyId, delta, layer: live.layer ?? 0, pressed });
    if (this.bestLink) this.sendOn(this.bestLink, { case: "encoderEvent", value });
  }

  /** What a swipe would do on the current page (deck_swipe_preview of the firmware); undefined = nothing. */
  swipeEffect(direction: SwipeDirection): SwipeEffect | undefined {
    const pages = this.layout?.pages ?? [];
    const at = pages.findIndex((p) => p.pageId === this.currentPageId);
    if (at < 0) return undefined;
    const own = pages[at]!.swipes.find((s) => s.direction === direction);
    let action = own?.action ?? SwipeAction.UNSPECIFIED;
    if (action === SwipeAction.UNSPECIFIED) {
      if (direction === SwipeDirection.LEFT) action = SwipeAction.NEXT_PAGE;
      if (direction === SwipeDirection.RIGHT) action = SwipeAction.PREV_PAGE;
    }
    let pageId: string | undefined;
    if (action === SwipeAction.NEXT_PAGE) pageId = pages[(at + 1) % pages.length]!.pageId;
    else if (action === SwipeAction.PREV_PAGE) pageId = pages[(at + pages.length - 1) % pages.length]!.pageId;
    else if (action === SwipeAction.BACK) pageId = this.openedFrom.at(-1) ?? this.startPageId;
    else if (action === SwipeAction.OPEN_PAGE) pageId = own!.targetPageId;
    else if (action === SwipeAction.HID) return own!.hidActions.length ? { action } : undefined;
    return pageId && pageId !== this.currentPageId && this.page(pageId) ? { action, pageId } : undefined;
  }

  /** Swipes on the current page. Returns false if that does nothing. */
  swipe(direction: SwipeDirection): boolean {
    const effect = this.swipeEffect(direction);
    if (!effect) return false;
    const from = this.currentPageId;
    if (effect.action === SwipeAction.HID) {
      if (this.options.hostKeys) this.sendKey(from, SWIPE_KEYS[direction]!);
      else {
        const { hidActions, delaysMs } = this.page(from)!.swipes.find((s) => s.direction === direction)!;
        this.hidLog.push({ pageId: from, keyId: SWIPE_KEYS[direction]!, actions: hidActions, delaysMs });
      }
      return true;
    }
    if (effect.action === SwipeAction.OPEN_PAGE) this.openedFrom.push(from);
    else if (effect.action === SwipeAction.BACK) this.openedFrom.pop();
    else this.openedFrom = [];
    this.currentPageId = effect.pageId!;
    return true;
  }

  get startPageId(): string {
    return this.layout?.startPageId || this.layout?.pages[0]?.pageId || "";
  }

  /** Simulates a key of the question. Throws if the question has no such key now. */
  answerQuestion(action: QuestionAction): void {
    const q = this.question;
    const close = action === QuestionAction.CLOSE;
    const has =
      (action === QuestionAction.FIRST && q && q.answers.length > 0) ||
      (action === QuestionAction.SECOND && q && q.answers.length > 1) ||
      (action === QuestionAction.OPEN && q && q.answers.length === 0 && q.open) ||
      (action === QuestionAction.NEXT && q?.next) ||
      close;
    if (!q || !has || (this.questionWaiting && !close)) throw new Error(`the question has no key ${QuestionAction[action]} now`);
    if (!close) this.questionWaiting = true;
    if (this.bestLink) this.sendOn(this.bestLink, { case: "questionAnswer", value: create(QuestionAnswerSchema, { id: q.id, action }) });
  }

  page(pageId: string): Page | undefined {
    return this.layout?.pages.find((p) => p.pageId === pageId);
  }

  tile(pageId: string, keyId: string): TileView | undefined {
    const tile = this.page(pageId)?.tiles.find((t) => t.keyId === keyId);
    if (!tile) return undefined;
    const live = this.live.get(`${pageId}/${keyId}`) ?? ({ on: false } as TileLive);
    const base = live.on && tile.toggleOn ? tile.toggleOn : tile;
    return {
      tile,
      label: live.label ?? base.label,
      iconId: live.iconId ?? base.iconId,
      bgColor: live.bgColor ?? base.bgColor,
      valueText: live.valueText ?? "",
      progress: live.progress ?? -1,
      on: live.on,
      layer: live.layer ?? 0,
    };
  }

  /** What the host set on a tile, without the layout's own values. */
  liveOf(pageId: string, keyId: string): Readonly<TileLive> | undefined {
    return this.live.get(`${pageId}/${keyId}`);
  }

  /** A log line like ESP-IDF's, e.g. "I (1234) deckpult: link usb: session started". */
  log(message: string): void {
    const line = `I (${Date.now() - this.started}) deckpult: ${message}`.replace(/[\0\r\n]/g, " ");
    this.options.onLog?.(line);
    const bytes = new TextEncoder().encode(`${line}\n\0`); // the zero byte lets the app show the line at once
    for (const write of this.usbSinks.values()) write(bytes);
  }

  private liveState(pageId: string, keyId: string): TileLive {
    const key = `${pageId}/${keyId}`;
    let live = this.live.get(key);
    if (!live) this.live.set(key, (live = { on: false }));
    return live;
  }

  private startSession(link: DeckLink): void {
    link.started = true;
    this.touch(link);
    this.log(`link ${transportName(link.transport)}: session started`);
    this.sendOn(link, { case: "hello", value: helloFromBoard(this.options.board, {
      ...this.options,
      transport: link.transport,
      firmwareVersion: this.firmwareVersion,
      firmwareUpdate: this.firmware !== undefined,
    }) });
  }

  /** Forgets everything of the link's session; a half-sent layout is discarded. */
  private resetSession(link: DeckLink): void {
    clearTimeout(link.idleTimer);
    link.idleTimer = undefined;
    link.seq = 0;
    link.lastReceivedSeq = 0;
    link.hostAck = 0;
    link.helloAck = undefined;
    link.mismatch = false;
    link.staged = undefined;
    link.pendingIcons.clear();
    if (link.transport === Transport.USB) {
      link.started = false;
      this.firmware?.stop();
    }
  }

  /** Something valid arrived: restart the idle timer (rule 3). */
  private touch(link: DeckLink): void {
    clearTimeout(link.idleTimer);
    link.idleTimer = setTimeout(() => {
      this.log(`link ${transportName(link.transport)}: nothing from the host for ${this.timing.idleTimeoutMs} ms`);
      if (link.transport === Transport.USB) {
        const wasBest = link === this.bestLink;
        this.resetSession(link); // the port stays; wait for the host to open a new session
        this.reportWifi();
        if (wasBest && this.bestLink) this.sendLayoutState(this.bestLink);
      } else {
        link.port.close();
        this.linkLost(link);
      }
    }, this.timing.idleTimeoutMs);
  }

  private sendOn(link: DeckLink, body: Body): number {
    const envelope = create(EnvelopeSchema, { seq: ++link.seq, ack: link.lastReceivedSeq, body });
    this.sent.push(envelope);
    this.options.onEnvelope?.("out", envelope, link.transport);
    link.port.send(toBinary(EnvelopeSchema, envelope));
    return envelope.seq;
  }

  private fail(link: DeckLink, code: ErrorCode, message: string, inReplyTo: number): void {
    this.sendOn(link, { case: "error", value: create(ErrorSchema, { code, message, inReplyTo }) });
  }

  private handle(link: DeckLink, { seq, body }: Envelope): void {
    if ((!link.helloAck || link.mismatch) && !RULE_2.has(body.case) && !(link.mismatch && FIRMWARE.has(body.case))) {
      const why = link.mismatch ? "protocol version mismatch" : "expected helloAck";
      return this.fail(link, ErrorCode.UNEXPECTED_MESSAGE, `${why}, got ${body.case ?? "empty body"}`, seq);
    }
    switch (body.case) {
      case "helloAck": {
        const first = link.helloAck === undefined;
        link.helloAck = body.value;
        link.mismatch = body.value.protocolVersion !== ProtocolVersion.CURRENT;
        if (link.mismatch) {
          this.log(`link ${transportName(link.transport)}: host speaks protocol ${body.value.protocolVersion}, we ${ProtocolVersion.CURRENT}`);
        } else if (first) {
          this.log(`link ${transportName(link.transport)}: connected to ${body.value.hostName}`);
        }
        if (link.transport === Transport.WIFI) this.autoWifiDelay = 0;
        link.onHelloAck?.();
        this.reportWifi(link === this.bestLink);
        if (link === this.bestLink) this.sendLayoutState(link);
        return;
      }
      case "ping":
        this.sendOn(link, { case: "pong", value: create(PongSchema, { timestampMs: body.value.timestampMs }) });
        return;
      case "pong":
      case "error":
        return; // kept in `received`
      case "layoutBegin":
        link.staged = { begin: body.value, pages: new Array<Page | undefined>(body.value.pageCount).fill(undefined) };
        return;
      case "layoutPage": {
        const { revision, index, page } = body.value;
        const staged = link.staged;
        if (!staged) return this.fail(link, ErrorCode.BAD_LAYOUT, "LayoutPage without LayoutBegin", seq);
        if (revision !== staged.begin.revision) {
          return this.fail(link, ErrorCode.BAD_LAYOUT, `LayoutPage revision ${revision}, expected ${staged.begin.revision}`, seq);
        }
        if (index >= staged.pages.length) return this.fail(link, ErrorCode.BAD_LAYOUT, `LayoutPage index ${index} out of range`, seq);
        if (!page) return this.fail(link, ErrorCode.BAD_LAYOUT, "LayoutPage without page", seq);
        staged.pages[index] = page;
        return;
      }
      case "layoutCommit":
        return this.commit(link, body.value.revision, seq);
      case "tileUpdate": {
        const u = body.value;
        if (u.pageId === SIDE_PAGE) {
          // Side strips (docs/ARCHITECTURE.md): the same rule as for tiles, absent = unchanged.
          if (u.keyId === "volume") {
            if (u.progress !== undefined) this.side.volume = u.progress;
            if (u.toggleState !== undefined) this.side.muted = u.toggleState;
          } else if (u.keyId === "media") {
            if (u.valueText !== undefined) this.side.media = u.valueText;
            if (u.toggleState !== undefined) this.side.mediaHost = u.toggleState;
          } else {
            this.fail(link, ErrorCode.UNKNOWN_TILE, `unknown side control ${u.keyId}`, seq);
          }
          return;
        }
        if (u.pageId === WEATHER_PAGE) {
          if (!WEATHER_KEYS.has(u.keyId))
            return this.fail(link, ErrorCode.UNKNOWN_TILE, `unknown weather field ${u.keyId}`, seq);
          const old = this.weather.get(u.keyId);
          this.weather.set(u.keyId, {
            label: u.label ?? old?.label ?? "",
            value: u.valueText ?? old?.value ?? "",
            icon: u.iconId ?? old?.icon ?? "",
          });
          return;
        }
        if (!this.page(u.pageId)) return this.fail(link, ErrorCode.UNKNOWN_PAGE, `unknown page ${u.pageId}`, seq);
        if (!this.tile(u.pageId, u.keyId)) return this.fail(link, ErrorCode.UNKNOWN_TILE, `unknown tile ${u.keyId}`, seq);
        const live = this.liveState(u.pageId, u.keyId);
        // Absent = leave unchanged; present (even empty) = replace.
        if (u.label !== undefined) live.label = u.label;
        if (u.iconId !== undefined) live.iconId = u.iconId;
        if (u.bgColor !== undefined) live.bgColor = u.bgColor;
        if (u.valueText !== undefined) live.valueText = u.valueText;
        if (u.progress !== undefined) live.progress = u.progress;
        if (u.toggleState !== undefined) live.on = u.toggleState;
        return;
      }
      case "settingsUpdate": {
        const s = body.value;
        if (s.brightness !== undefined) this.settings.brightness = s.brightness;
        if (s.sleepAfterS !== undefined) this.settings.sleepAfterS = s.sleepAfterS;
        if (s.screensaver !== undefined) this.settings.screensaver = s.screensaver;
        if (s.hostSwitchMode !== undefined) this.settings.hostSwitchMode = s.hostSwitchMode;
        if (s.language !== undefined) this.settings.language = s.language;
        if (s.light !== undefined) this.settings.light = s.light;
        return;
      }
      case "iconChunk":
        return this.iconChunk(link, body.value.iconId, body.value.offset, body.value.totalSize, body.value.data, seq);
      case "layoutPageRequest": {
        const { revision, index } = body.value;
        if (revision !== (this.layout?.revision ?? 0)) {
          return this.fail(link, ErrorCode.BAD_LAYOUT, `revision ${this.layout?.revision ?? 0} is active, not ${revision}`, seq);
        }
        const page = this.layout?.pages[index];
        if (!page) return this.fail(link, ErrorCode.UNKNOWN_PAGE, `no page ${index}`, seq);
        this.sendOn(link, { case: "layoutPage", value: create(LayoutPageSchema, { revision, index, page }) });
        return;
      }
      case "iconRequest": {
        const { iconId, offset } = body.value;
        const icon = this.icons.get(iconId);
        if (!icon || offset >= icon.length) return this.fail(link, ErrorCode.UNKNOWN_ICON, `no icon ${iconId} at ${offset}`, seq);
        const data = icon.slice(offset, offset + ICON_CHUNK_BYTES);
        this.sendOn(link, { case: "iconChunk", value: create(IconChunkSchema, { iconId, offset, totalSize: icon.length, data }) });
        return;
      }
      case "firmwareBegin":
      case "firmwareChunk":
      case "firmwareFinish":
        void this.firmwareMessage(link, body, seq);
        return;
      case "screenPower":
        this.screenOn = body.value.on;
        return;
      case "question":
        this.question = body.value.id ? body.value : undefined;
        this.questionWaiting = false;
        return;
      case "activePage":
        if (!this.page(body.value.pageId)) return this.fail(link, ErrorCode.UNKNOWN_PAGE, `unknown page ${body.value.pageId}`, seq);
        this.currentPageId = body.value.pageId;
        this.openedFrom = [];
        return;
      case "wifiConfig":
        return this.wifiConfigured(link, body.value, seq);
      default:
        return this.fail(link, ErrorCode.UNEXPECTED_MESSAGE, `unexpected ${body.case ?? "empty body"} from host`, seq);
    }
  }

  private commit(link: DeckLink, revision: number, seq: number): void {
    const staged = link.staged;
    link.staged = undefined;
    if (!staged) return this.fail(link, ErrorCode.BAD_LAYOUT, "LayoutCommit without LayoutBegin", seq);
    if (revision !== staged.begin.revision) {
      return this.fail(link, ErrorCode.BAD_LAYOUT, `LayoutCommit revision ${revision}, expected ${staged.begin.revision}`, seq);
    }
    const missing = staged.pages.flatMap((p, i) => (p ? [] : [i]));
    if (missing.length > 0) return this.fail(link, ErrorCode.BAD_LAYOUT, `missing pages ${missing.join(",")}`, seq);
    const pages = staged.pages as Page[];
    if (pages.length === 0) return this.fail(link, ErrorCode.BAD_LAYOUT, "layout has no pages", seq);
    if (new Set(pages.map((p) => p.pageId)).size !== pages.length) {
      return this.fail(link, ErrorCode.BAD_LAYOUT, "duplicate page ids", seq);
    }
    const { layoutId, startPageId, rotation, wallpaper, transition } = staged.begin;
    if (startPageId && !pages.some((p) => p.pageId === startPageId)) {
      return this.fail(link, ErrorCode.BAD_LAYOUT, `unknown start page ${startPageId}`, seq);
    }
    if (![0, 90, 180, 270].includes(rotation)) return this.fail(link, ErrorCode.BAD_LAYOUT, `rotation ${rotation}`, seq);
    this.layout = { layoutId, revision, startPageId, rotation, wallpaper, transition, pages };
    link.committed = true;
    if (!this.options.borrowsLayout || !this.page(this.currentPageId)) {
      this.currentPageId = startPageId || pages[0]!.pageId;
      this.openedFrom = [];
    }
    this.openedFrom = this.openedFrom.filter((id) => this.page(id));
    this.live.clear();
    const used = this.usedIcons();
    for (const id of this.icons.keys()) if (!used.has(id)) this.icons.delete(id);
    this.log(`layout ${layoutId} revision ${revision} active (${pages.length} pages)`);
    this.sendLayoutState(link);
  }

  private async firmwareMessage(link: DeckLink, body: Body, seq: number): Promise<void> {
    const firmware = this.firmware;
    if (!firmware) return this.fail(link, ErrorCode.UNEXPECTED_MESSAGE, "this firmware takes no updates", seq);
    let problem = FirmwareProblem.UNEXPECTED;
    if (link.transport === Transport.USB) {
      if (body.case === "firmwareBegin") problem = await firmware.begin(body.value.header, this.options.board.id, this.firmwareVersion);
      if (body.case === "firmwareChunk") problem = firmware.chunk(body.value.offset, body.value.data);
      if (body.case === "firmwareFinish") problem = await firmware.finish();
    }
    if (link.closed || !link.started) return; // the link went away meanwhile
    const good = problem === FirmwareProblem.UNSPECIFIED;
    const restart = good && body.case === "firmwareFinish";
    const state = restart ? FirmwareState.RESTARTING : good ? FirmwareState.RECEIVING : FirmwareState.REFUSED;
    this.sendOn(link, { case: "firmwareStatus", value: create(FirmwareStatusSchema, { state, written: firmware.written, problem }) });
    if (restart) {
      if (!this.options.firmwareGoesBack) this.firmwareVersion = firmware.version;
      this.log(`update: restarting, firmware ${this.firmwareVersion}`);
      for (const l of [...this.links]) {
        if (l.transport === Transport.USB) {
          this.resetSession(l); // silent until the host opens a session again
        } else {
          l.port.close();
          this.linkLost(l);
        }
      }
    } else if (!good && link.transport === Transport.USB) {
      firmware.stop();
    }
  }

  /** Uploaded icons the layout uses, in the order of their first use. */
  private usedIcons(): Set<string> {
    const tiles = (this.layout?.pages ?? []).flatMap((p) => p.tiles);
    return new Set(tiles.flatMap((t) => [t.iconId, t.toggleOn?.iconId ?? ""]).filter(isUploadedIconId));
  }

  /** Ids of uploaded icons the layout uses and the deck does not have. */
  missingIcons(): string[] {
    return [...this.usedIcons()].filter((id) => !this.icons.has(id));
  }

  private sendLayoutState(link: DeckLink): void {
    if (this.options.borrowsLayout && !link.committed) return void this.sendOn(link, { case: "layoutState", value: create(LayoutStateSchema) });
    this.sendOn(link, {
      case: "layoutState",
      value: create(LayoutStateSchema, {
        layoutId: this.layout?.layoutId ?? "",
        revision: this.layout?.revision ?? 0,
        pageCount: this.layout?.pages.length ?? 0,
        startPageId: this.layout?.startPageId ?? "",
        rotation: this.layout?.rotation ?? 0,
        wallpaper: this.layout?.wallpaper ?? "",
        transition: this.layout?.transition ?? PageTransition.UNSPECIFIED,
        missingIcons: this.missingIcons().slice(0, 64),
      }),
    });
  }

  private iconChunk(link: DeckLink, iconId: string, offset: number, totalSize: number, data: Uint8Array, seq: number): void {
    let pending = link.pendingIcons.get(iconId);
    if (!isUploadedIconId(iconId) || data.length === 0 || data.length > ICON_CHUNK_BYTES || totalSize > MAX_ICON_BYTES) {
      link.pendingIcons.delete(iconId);
      return this.fail(link, ErrorCode.BAD_ICON_CHUNK, `bad chunk for ${iconId}: id or size`, seq);
    }
    if (offset === 0) {
      pending = { data: new Uint8Array(totalSize), received: 0 };
      link.pendingIcons.set(iconId, pending);
    }
    if (!pending || offset !== pending.received || totalSize !== pending.data.length || offset + data.length > totalSize) {
      link.pendingIcons.delete(iconId);
      return this.fail(link, ErrorCode.BAD_ICON_CHUNK, `bad chunk for ${iconId} at offset ${offset}`, seq);
    }
    pending.data.set(data, offset);
    pending.received += data.length;
    if (pending.received === totalSize) {
      link.pendingIcons.delete(iconId);
      const problem = checkIcon(iconId, pending.data);
      if (problem) return this.fail(link, ErrorCode.BAD_ICON_CHUNK, `${iconId}: ${problem}`, seq);
      const stored = [...this.icons].reduce((sum, [id, icon]) => (id === iconId ? sum : sum + icon.length), 0);
      if (stored + totalSize > (this.options.iconSpace ?? Infinity)) {
        return this.fail(link, ErrorCode.STORAGE_FULL, `no room for ${iconId}`, seq);
      }
      this.icons.set(iconId, pending.data);
      this.sendLayoutState(link);
    }
  }

  // ---- Wi-Fi set-up (docs/LINK.md, "Set-up") ----

  private wifiConfigured(link: DeckLink, config: WifiConfig, seq: number): void {
    if (link.transport === Transport.WIFI) {
      return this.fail(link, ErrorCode.UNEXPECTED_MESSAGE, "WifiConfig is accepted only over USB or Bluetooth", seq);
    }
    if (config.ssid !== "" && config.linkKey.length !== 32) {
      return this.fail(link, ErrorCode.UNEXPECTED_MESSAGE, "WifiConfig needs a 32-byte link_key", seq);
    }
    this.stopAutoWifi();
    for (const l of this.links.filter((l) => l.transport === Transport.WIFI)) {
      l.port.close();
      this.linkLost(l);
    }
    if (config.ssid === "") {
      this.wifiConfig = undefined;
      this.wifiPhase = "off";
      this.log("wifi: network and key forgotten");
    } else {
      this.wifiConfig = config;
      this.wifiPhase = "connecting";
      this.log(`wifi: joining "${config.ssid}"`); // never the password or the key
    }
    this.sendWifiStatus(link); // the answer to WifiConfig, on the link it came from
    if (config.ssid !== "" && this.options.autoWifi) {
      // A virtual deck is always "in the network": go straight to looking for the host.
      this.wifiPhase = "searching";
      this.reportWifi();
      this.autoWifiDelay = 0;
      this.autoWifiConnect();
    }
  }

  private autoWifiConnect(): void {
    const config = this.wifiConfig;
    if (!config) return;
    if (!config.hostAddress || !config.port) {
      this.log("wifi: no host address in WifiConfig and no mDNS in the virtual deck; waiting");
      return;
    }
    const host = config.hostAddress.includes(":") ? `[${config.hostAddress}]` : config.hostAddress;
    const url = `ws://${host}:${config.port}${WIFI_PATH}`;
    let link: DeckLink | undefined;
    const client = new WifiClient(
      url,
      { deviceId: this.deviceId, linkKey: config.linkKey, webSocket: this.options.webSocket },
      {
        open: () => {
          link = this.openLink(Transport.WIFI, { send: (e) => client.send(e), close: () => client.close() });
        },
        envelope: (bytes) => link && this.receiveOn(link, bytes),
        closed: (reason) => {
          this.wifiClients.delete(client);
          if (link) this.linkLost(link);
          if (this.autoWifiClient !== client) return;
          this.autoWifiClient = undefined;
          this.autoWifiDelay = Math.min(
            this.timing.wifiRetryMaxMs,
            this.autoWifiDelay === 0 ? this.timing.wifiRetryMinMs : this.autoWifiDelay * 2,
          );
          this.log(`wifi: ${reason}; retry in ${this.autoWifiDelay} ms`);
          this.autoWifiTimer = setTimeout(() => this.autoWifiConnect(), this.autoWifiDelay);
        },
      },
    );
    this.autoWifiClient = client;
    this.wifiClients.add(client);
  }

  private stopAutoWifi(): void {
    clearTimeout(this.autoWifiTimer);
    this.autoWifiTimer = undefined;
    const client = this.autoWifiClient;
    this.autoWifiClient = undefined;
    client?.close();
  }

  /** Sends WifiStatus on the best link when the state changed (or always, with `force`). */
  private reportWifi(force = false): void {
    if (this.options.board.capabilities?.wifi !== true) return;
    const link = this.bestLink;
    if (!link) return;
    if (!force && this.wifiState === this.reportedWifi) return;
    this.sendWifiStatus(link);
  }

  private sendWifiStatus(link: DeckLink): void {
    const state = this.wifiState;
    this.reportedWifi = state;
    this.sendOn(link, { case: "wifiStatus", value: create(WifiStatusSchema, { state, ssid: this.wifiConfig?.ssid ?? "", ip: "" }) });
  }
}

function transportName(transport: Transport): string {
  return transport === Transport.USB ? "usb" : transport === Transport.BLE ? "ble" : transport === Transport.WIFI ? "wifi" : "?";
}

function isHidToggle(tile: Tile): boolean {
  return tile.hidActions.length > 0 || (tile.toggleOn?.hidActions.length ?? 0) > 0;
}
