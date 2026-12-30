// The deck itself: the virtual deck of tools/virtual-deck, kept connected to the computer, with what the screen needs to
// follow it.
import { toJson } from "@bufbuild/protobuf";
import type { MessageKey } from "../../editor/src/lib/i18n";
import { createTranslator, type Locale, LOCALES, pickLocale } from "../../editor/src/lib/i18n";
import type { LiveTile } from "../../editor/src/lib/bridge/types";
import { decodeIcon, toRgba } from "../../editor/src/lib/icons/dpi";
import { symbolGlyph } from "../../editor/src/lib/icons/symbols";
import type { Page } from "../../editor/src/lib/model/types";
import { type Page as WirePage, PageSchema, TileKind, VirtualDeck } from "../../tools/virtual-deck/src/index.js";
import type { Credentials } from "./credentials";

const RETRY_MIN_MS = 1000;
const RETRY_MAX_MS = 10_000;
/** After this long out of sight the system has probably cut the connection without telling. */
const AWAY_MS = 3000;
/** A connection that ends sooner was no success: perhaps the same code is open on another device, which took it over. */
const STABLE_MS = 15_000;

export type Status = "connecting" | "connected" | "outdated";

export interface Size {
  width: number;
  height: number;
}

export class DeckSession {
  status = $state<Status>("connecting");
  /** The computer's name, once known. */
  hostName = $state("");
  readonly deck: VirtualDeck;

  /** Counts what may have changed the screen: the deck itself is no reactive object. */
  private version = $state(0);
  private readonly board = {
    id: "web-deck",
    display: { width: 1024, height: 768, shape: "rect" },
    touch: { points: 5 },
    capabilities: { usb_hid: false, ble: false, wifi: true },
  };
  private retry: ReturnType<typeof setTimeout> | undefined;
  private delay = RETRY_MIN_MS;
  private busy = false;
  private hiddenAt = 0;
  private connectedAt = 0;
  private appVersion = "";
  private readonly pages = new WeakMap<WirePage, Page>();
  private readonly images = new Map<string, { url: string; w: number; h: number } | null>();

  constructor(
    credentials: Credentials,
    private readonly url: string,
    webSocket?: typeof WebSocket,
    private readonly reload: () => void = () => location.reload(),
  ) {
    this.deck = new VirtualDeck({
      board: this.board,
      ...credentials,
      firmwareVersion: "web",
      hostKeys: true,
      borrowsLayout: true,
      questions: false,
      webSocket,
      onEnvelope: (_, { body }) => {
        if (body.case !== "ping" && body.case !== "pong") queueMicrotask(() => this.version++);
      },
      onLinkLost: () => this.lost(),
    });
  }

  /** The size in deck pixels, told to the computer when connecting: always as if it lay on its long side. */
  resize({ width, height }: Size): void {
    this.board.display = { ...this.board.display, width: Math.max(width, height), height: Math.min(width, height) };
  }

  start(): void {
    document.addEventListener("visibilitychange", this.visibilityChanged);
    window.addEventListener("online", this.connectNow);
    // After the first layout of the page, which gives the size.
    this.retry = setTimeout(this.connectNow, 0);
  }

  stop(): void {
    document.removeEventListener("visibilitychange", this.visibilityChanged);
    window.removeEventListener("online", this.connectNow);
    clearTimeout(this.retry);
    this.busy = true; // no way back
    void this.deck.close();
  }

  private readonly visibilityChanged = () => {
    if (document.hidden) {
      this.hiddenAt = Date.now();
    } else if (Date.now() - this.hiddenAt > AWAY_MS) {
      if (this.deck.links.length) void this.deck.close(); // leads to lost()
      this.delay = 0;
      this.lost();
    }
  };

  private readonly connectNow = () => {
    clearTimeout(this.retry);
    this.retry = undefined;
    if (this.busy || this.deck.connected) return;
    this.busy = true;
    this.deck.connect(this.url).then(
      (ack) => {
        this.busy = false;
        this.connectedAt = Date.now();
        this.hostName = ack.hostName;
        if (!this.deck.connected) {
          this.status = "outdated";
          return;
        }
        // The computer has a new DeckPult, and with it a new page.
        if (this.appVersion && this.appVersion !== ack.appVersion) this.reload();
        this.appVersion = ack.appVersion;
        this.status = "connected";
      },
      () => {
        this.busy = false;
        this.lost();
      },
    );
  };

  private lost(): void {
    if (this.busy) return;
    this.status = "connecting";
    if (this.connectedAt && Date.now() - this.connectedAt > STABLE_MS) this.delay = RETRY_MIN_MS;
    this.connectedAt = 0;
    if (this.retry !== undefined) clearTimeout(this.retry);
    this.retry = setTimeout(this.connectNow, this.delay);
    this.delay = Math.min(RETRY_MAX_MS, Math.max(RETRY_MIN_MS, this.delay * 2));
  }

  // ---- What the screen shows. Every getter reads `version`, so that it is asked again after a change. ----

  /** Call after everything that changes the deck from this side. */
  touched(): void {
    this.version++;
  }

  get pageId(): string {
    void this.version;
    return this.deck.currentPageId;
  }

  get layout() {
    void this.version;
    return this.deck.layout;
  }

  get settings() {
    void this.version;
    return { ...this.deck.settings };
  }

  get screenOn(): boolean {
    void this.version;
    return this.deck.screenOn;
  }

  /** A page as the editor's drawing code knows it. */
  page(pageId: string): Page | undefined {
    void this.version;
    const wire = this.deck.page(pageId);
    if (!wire) return undefined;
    let page = this.pages.get(wire);
    if (!page) this.pages.set(wire, (page = toJson(PageSchema, wire) as unknown as Page));
    return page;
  }

  live(pageId: string, keyId: string): LiveTile {
    void this.version;
    const { layer = 0, ...live } = this.deck.liveOf(pageId, keyId) ?? { on: false };
    const dial = this.deck.tile(pageId, keyId)?.tile.kind === TileKind.ENCODER;
    return { pageId, keyId, ...live, valueText: live.valueText || (dial ? `L${layer + 1}` : "") };
  }

  // ---- TileHost ----

  get locale(): Locale {
    const chosen = this.settings.language;
    return LOCALES.find((l) => l === chosen) ?? pickLocale(navigator.languages);
  }

  private readonly translate = $derived(createTranslator(this.locale));
  t = (key: MessageKey, params?: Record<string, string>): string => this.translate(key, params);

  iconUrl = (iconId: string | undefined): string => (iconId && !symbolGlyph(iconId) ? (this.image(iconId)?.url ?? "") : "");
  iconSize = (iconId: string | undefined): { w: number; h: number } | null => (iconId ? this.image(iconId) : null);

  private image(iconId: string) {
    void this.version;
    const known = this.images.get(iconId);
    if (known !== undefined) return known;
    const file = this.deck.icons.get(iconId);
    if (!file) return null; // still on its way
    const icon = decodeIcon(file);
    let image: { url: string; w: number; h: number } | null = null;
    if (typeof icon !== "string") {
      const canvas = document.createElement("canvas");
      canvas.width = icon.width;
      canvas.height = icon.height;
      canvas.getContext("2d")?.putImageData(new ImageData(new Uint8ClampedArray(toRgba(icon)), icon.width, icon.height), 0, 0);
      image = { url: canvas.toDataURL(), w: icon.width, h: icon.height };
    }
    this.images.set(iconId, image);
    return image;
  }
}
