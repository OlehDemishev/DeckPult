// The device side of the DeckPult protocol over WebSocket: one protobuf Envelope per binary message.
// The deck is the WebSocket client and connects to the host app. Browser-safe: no Node imports.
import { create, fromBinary, toBinary } from "@bufbuild/protobuf";
import {
  type Envelope,
  EnvelopeSchema,
  ErrorCode,
  ErrorSchema,
  type HelloAck,
  type HidAction,
  KeyEventSchema,
  type LayoutBegin,
  type Page,
  PongSchema,
  PressType,
  type Tile,
  TileKind,
} from "./gen/deckpult_pb.js";
import { type BoardProfile, type HelloOptions, helloFromBoard } from "./board.js";

export type Body = Envelope["body"];

export interface Layout {
  layoutId: string;
  revision: number;
  startPageId: string;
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
}

/** Live values set by TileUpdate; undefined = not set, use the layout's value. */
interface TileLive {
  label?: string;
  iconId?: string;
  bgColor?: number;
  valueText?: string;
  progress?: number;
  on: boolean;
}

export interface DeckOptions extends HelloOptions {
  board: BoardProfile;
  /** WebSocket constructor; defaults to the global one (browsers, Node >= 22). */
  webSocket?: typeof WebSocket;
  /** Called for every envelope sent ("out") or received ("in"), e.g. for logging. */
  onEnvelope?: (direction: "in" | "out", envelope: Envelope) => void;
}

export class VirtualDeck {
  layout: Layout | undefined;
  currentPageId = "";
  settings: Settings = {};
  helloAck: HelloAck | undefined;
  readonly icons = new Map<string, Uint8Array>();
  readonly hidLog: HidRecord[] = [];
  readonly received: Envelope[] = [];
  readonly sent: Envelope[] = [];
  /** Last `ack` the host sent, i.e. the last of our seqs it has seen. */
  hostAck = 0;

  private socket: WebSocket | undefined;
  private seq = 0;
  private lastReceivedSeq = 0;
  private live = new Map<string, TileLive>();
  private openedFrom: string[] = []; // pages to go back to, newest last
  private staged: { begin: LayoutBegin; pages: (Page | undefined)[] } | undefined;
  private pendingIcons = new Map<string, { data: Uint8Array; received: number }>();

  constructor(private readonly options: DeckOptions) {}

  get connected(): boolean {
    return this.socket?.readyState === 1; // OPEN
  }

  /** Opens the link, sends Hello and resolves with the host's HelloAck. */
  connect(url: string, timeoutMs = 5000): Promise<HelloAck> {
    const WS = this.options.webSocket ?? globalThis.WebSocket;
    this.seq = 0;
    this.lastReceivedSeq = 0;
    this.hostAck = 0;
    this.helloAck = undefined;
    const socket = new WS(url);
    socket.binaryType = "arraybuffer";
    this.socket = socket;

    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        reject(new Error(`no HelloAck from ${url} within ${timeoutMs} ms`));
        socket.close();
      }, timeoutMs);
      socket.onopen = () => {
        this.send({ case: "hello", value: helloFromBoard(this.options.board, this.options) });
      };
      socket.onmessage = (event: MessageEvent) => {
        this.receive(event.data);
        if (this.helloAck) {
          clearTimeout(timer);
          resolve(this.helloAck);
        }
      };
      socket.onerror = () => {
        clearTimeout(timer);
        reject(new Error(`cannot connect to ${url}`));
      };
      socket.onclose = () => {
        clearTimeout(timer);
        this.staged = undefined; // a lost link discards a half-sent layout
        this.pendingIcons.clear();
        reject(new Error(`link to ${url} closed`)); // no-op once resolved
      };
    });
  }

  close(): Promise<void> {
    const socket = this.socket;
    if (!socket || socket.readyState === 3) return Promise.resolve();
    return new Promise((resolve) => {
      socket.addEventListener("close", () => resolve());
      socket.close();
    });
  }

  /** Simulates a press of a tile on the current page. Throws if the tile does not exist. */
  press(keyId: string, options: { long?: boolean } = {}): void {
    const pageId = this.currentPageId;
    const view = this.tile(pageId, keyId);
    if (!view) throw new Error(`no tile "${keyId}" on page "${pageId || "(none)"}"`);
    const { tile } = view;

    if (tile.kind === TileKind.HID) {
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
    if (tile.kind === TileKind.TOGGLE && isHidToggle(tile)) {
      // Switching on runs Tile.hid_actions, switching off runs ToggleOn.hid_actions; the device flips the state.
      const live = this.liveState(pageId, keyId);
      const source = live.on ? tile.toggleOn : tile;
      this.hidLog.push({ pageId, keyId, actions: source?.hidActions ?? [], delaysMs: source?.delaysMs ?? [] });
      live.on = !live.on;
      return;
    }
    // Everything else (host tiles, host toggles, widgets, encoders) is handled by the host.
    const presses = options.long
      ? [PressType.DOWN, PressType.LONG, PressType.UP]
      : [PressType.DOWN, PressType.UP];
    for (const press of presses) this.send({ case: "keyEvent", value: create(KeyEventSchema, { pageId, keyId, press }) });
  }

  page(pageId: string): Page | undefined {
    return this.layout?.pages.find((p) => p.pageId === pageId);
  }

  tile(pageId: string, keyId: string): TileView | undefined {
    const tile = this.page(pageId)?.tiles.find((t) => t.keyId === keyId);
    if (!tile) return undefined;
    const live = this.live.get(`${pageId}/${keyId}`) ?? { on: false };
    const base = live.on && tile.toggleOn ? tile.toggleOn : tile;
    return {
      tile,
      label: live.label ?? base.label,
      iconId: live.iconId ?? base.iconId,
      bgColor: live.bgColor ?? base.bgColor,
      valueText: live.valueText ?? "",
      progress: live.progress ?? -1,
      on: live.on,
    };
  }

  private liveState(pageId: string, keyId: string): TileLive {
    const key = `${pageId}/${keyId}`;
    let live = this.live.get(key);
    if (!live) this.live.set(key, (live = { on: false }));
    return live;
  }

  private send(body: Body): number {
    const envelope = create(EnvelopeSchema, { seq: ++this.seq, ack: this.lastReceivedSeq, body });
    this.sent.push(envelope);
    this.options.onEnvelope?.("out", envelope);
    this.socket?.send(toBinary(EnvelopeSchema, envelope));
    return envelope.seq;
  }

  private fail(code: ErrorCode, message: string, inReplyTo: number): void {
    this.send({ case: "error", value: create(ErrorSchema, { code, message, inReplyTo }) });
  }

  private receive(data: unknown): void {
    if (!(data instanceof ArrayBuffer)) return this.fail(ErrorCode.UNEXPECTED_MESSAGE, "expected a binary message", 0);
    let envelope: Envelope;
    try {
      envelope = fromBinary(EnvelopeSchema, new Uint8Array(data));
    } catch {
      return this.fail(ErrorCode.UNEXPECTED_MESSAGE, "cannot decode Envelope", 0);
    }
    this.lastReceivedSeq = envelope.seq;
    this.hostAck = envelope.ack;
    this.received.push(envelope);
    this.options.onEnvelope?.("in", envelope);
    this.handle(envelope);
  }

  private handle({ seq, body }: Envelope): void {
    if (!this.helloAck && body.case !== "helloAck" && body.case !== "ping") {
      return this.fail(ErrorCode.UNEXPECTED_MESSAGE, `expected helloAck, got ${body.case ?? "empty body"}`, seq);
    }
    switch (body.case) {
      case "helloAck":
        this.helloAck = body.value;
        return;
      case "ping":
        this.send({ case: "pong", value: create(PongSchema, { timestampMs: body.value.timestampMs }) });
        return;
      case "pong":
      case "error":
        return; // kept in `received`
      case "layoutBegin":
        this.staged = { begin: body.value, pages: new Array<Page | undefined>(body.value.pageCount).fill(undefined) };
        return;
      case "layoutPage": {
        const { revision, index, page } = body.value;
        if (!this.staged) return this.fail(ErrorCode.BAD_LAYOUT, "LayoutPage without LayoutBegin", seq);
        if (revision !== this.staged.begin.revision) {
          return this.fail(ErrorCode.BAD_LAYOUT, `LayoutPage revision ${revision}, expected ${this.staged.begin.revision}`, seq);
        }
        if (index >= this.staged.pages.length) {
          return this.fail(ErrorCode.BAD_LAYOUT, `LayoutPage index ${index} out of range`, seq);
        }
        if (!page) return this.fail(ErrorCode.BAD_LAYOUT, "LayoutPage without page", seq);
        this.staged.pages[index] = page;
        return;
      }
      case "layoutCommit":
        return this.commit(body.value.revision, seq);
      case "tileUpdate": {
        const u = body.value;
        if (!this.page(u.pageId)) return this.fail(ErrorCode.UNKNOWN_PAGE, `unknown page ${u.pageId}`, seq);
        if (!this.tile(u.pageId, u.keyId)) return this.fail(ErrorCode.UNKNOWN_TILE, `unknown tile ${u.keyId}`, seq);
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
        return;
      }
      case "iconChunk":
        return this.iconChunk(body.value.iconId, body.value.offset, body.value.totalSize, body.value.data, seq);
      case "activePage":
        if (!this.page(body.value.pageId)) return this.fail(ErrorCode.UNKNOWN_PAGE, `unknown page ${body.value.pageId}`, seq);
        this.currentPageId = body.value.pageId;
        this.openedFrom = [];
        return;
      default:
        return this.fail(ErrorCode.UNEXPECTED_MESSAGE, `unexpected ${body.case ?? "empty body"} from host`, seq);
    }
  }

  private commit(revision: number, seq: number): void {
    const staged = this.staged;
    this.staged = undefined;
    if (!staged) return this.fail(ErrorCode.BAD_LAYOUT, "LayoutCommit without LayoutBegin", seq);
    if (revision !== staged.begin.revision) {
      return this.fail(ErrorCode.BAD_LAYOUT, `LayoutCommit revision ${revision}, expected ${staged.begin.revision}`, seq);
    }
    const missing = staged.pages.flatMap((p, i) => (p ? [] : [i]));
    if (missing.length > 0) return this.fail(ErrorCode.BAD_LAYOUT, `missing pages ${missing.join(",")}`, seq);
    const pages = staged.pages as Page[];
    if (pages.length === 0) return this.fail(ErrorCode.BAD_LAYOUT, "layout has no pages", seq);
    if (new Set(pages.map((p) => p.pageId)).size !== pages.length) {
      return this.fail(ErrorCode.BAD_LAYOUT, "duplicate page ids", seq);
    }
    const { layoutId, startPageId } = staged.begin;
    if (startPageId && !pages.some((p) => p.pageId === startPageId)) {
      return this.fail(ErrorCode.BAD_LAYOUT, `unknown start page ${startPageId}`, seq);
    }
    this.layout = { layoutId, revision, startPageId, pages };
    this.currentPageId = startPageId || pages[0]!.pageId;
    this.openedFrom = [];
    this.live.clear();
  }

  private iconChunk(iconId: string, offset: number, totalSize: number, data: Uint8Array, seq: number): void {
    let pending = this.pendingIcons.get(iconId);
    if (offset === 0) {
      pending = { data: new Uint8Array(totalSize), received: 0 };
      this.pendingIcons.set(iconId, pending);
    }
    if (!pending || offset !== pending.received || totalSize !== pending.data.length || offset + data.length > totalSize) {
      this.pendingIcons.delete(iconId);
      return this.fail(ErrorCode.BAD_ICON_CHUNK, `bad chunk for ${iconId} at offset ${offset}`, seq);
    }
    pending.data.set(data, offset);
    pending.received += data.length;
    if (pending.received === totalSize) {
      this.icons.set(iconId, pending.data);
      this.pendingIcons.delete(iconId);
    }
  }
}

function isHidToggle(tile: Tile): boolean {
  return tile.hidActions.length > 0 || (tile.toggleOn?.hidActions.length ?? 0) > 0;
}
