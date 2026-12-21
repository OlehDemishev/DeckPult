// The deck's end of the Wi-Fi link: a WebSocket client that runs the DPW1 handshake and then carries one encrypted
// Envelope per binary message. Browser-safe (uses the global WebSocket and WebCrypto).
import { SerialQueue } from "./bytes.js";
import { MAX_ENVELOPE_BYTES } from "./timing.js";
import {
  encodeDeckHandshake,
  isLoopbackUrl,
  LINK_KEY_BYTES,
  parseHostHandshake,
  randomNonce,
  WifiCipher,
} from "./wifi.js";

export interface WifiClientOptions {
  deviceId: string;
  /** The deck's 32-byte link key. Required unless `insecure`. */
  linkKey?: Uint8Array;
  /** Plain envelopes without handshake or encryption: a test mode, refused for anything but loopback URLs. */
  insecure?: boolean;
  /** WebSocket constructor; defaults to the global one (browsers, Node >= 22). */
  webSocket?: typeof WebSocket;
}

export interface WifiClientHandlers {
  /** The channel is ready: the handshake is done (or, insecure, the socket is open). */
  open(): void;
  /** One decrypted, size-checked envelope. */
  envelope(bytes: Uint8Array): void;
  /** Called exactly once when the link ends, for whatever reason. */
  closed(reason: string): void;
}

/** Checks the options the way the CLI and the deck need them; throws a readable error. */
export function checkWifiOptions(url: string, options: Pick<WifiClientOptions, "linkKey" | "insecure">): void {
  if (options.insecure) {
    if (options.linkKey) throw new Error("use either a link key or the insecure test mode, not both");
    if (!isLoopbackUrl(url)) throw new Error("the insecure test mode is only allowed for loopback URLs (127.0.0.1, ::1, localhost)");
    return;
  }
  if (!options.linkKey) throw new Error("the Wi-Fi link needs the deck's link key (or the insecure test mode on loopback)");
  if (options.linkKey.length !== LINK_KEY_BYTES) throw new Error(`the link key must be ${LINK_KEY_BYTES} bytes`);
}

export class WifiClient {
  private readonly socket: WebSocket;
  private readonly queue = new SerialQueue();
  private cipher: WifiCipher | undefined;
  private nonceDeck: Uint8Array | undefined;
  private state: "connecting" | "handshake" | "open" | "closed" = "connecting";
  private lastSend: Promise<unknown> = Promise.resolve();

  constructor(
    url: string,
    private readonly options: WifiClientOptions,
    private readonly handlers: WifiClientHandlers,
  ) {
    checkWifiOptions(url, options);
    const WS = options.webSocket ?? globalThis.WebSocket;
    this.socket = new WS(url);
    this.socket.binaryType = "arraybuffer";
    this.socket.onopen = () => {
      if (this.options.insecure) {
        this.state = "open";
        this.handlers.open();
        return;
      }
      this.state = "handshake";
      this.nonceDeck = randomNonce();
      this.socket.send(encodeDeckHandshake(this.options.deviceId, this.nonceDeck));
    };
    this.socket.onmessage = (event: MessageEvent) => {
      const data = event.data;
      void this.queue.run(() => this.receive(data)).catch((error: unknown) => this.fail((error as Error).message));
    };
    this.socket.onerror = () => this.finish(`cannot connect to ${url}`);
    this.socket.onclose = () => this.finish(this.state === "open" ? "link closed" : `link to ${url} closed during set-up`);
  }

  get isOpen(): boolean {
    return this.state === "open";
  }

  /** Sends one encoded Envelope; dropped when the link is not open. */
  send(envelope: Uint8Array): void {
    if (this.state !== "open") return;
    if (!this.cipher) {
      this.socket.send(envelope.slice());
      return;
    }
    this.lastSend = this.cipher.seal(envelope).then(
      (packet) => {
        if (this.state === "open") this.socket.send(packet as Uint8Array<ArrayBuffer>);
      },
      (error: unknown) => this.fail((error as Error).message),
    );
  }

  /** Resolves when every envelope passed to send() so far has been handed to the socket. */
  flush(): Promise<void> {
    return this.lastSend.then(() => undefined);
  }

  /** Ends the link without a reason to the other side. */
  close(reason = "closed by the deck"): void {
    this.fail(reason);
  }

  private async receive(data: unknown): Promise<void> {
    if (this.state === "closed") return;
    if (!(data instanceof ArrayBuffer)) return this.fail("text message on the link");
    const bytes = new Uint8Array(data);
    if (this.state === "handshake") {
      const nonceHost = parseHostHandshake(bytes);
      this.cipher = await WifiCipher.create("deck", this.options.linkKey!, this.options.deviceId, this.nonceDeck!, nonceHost);
      if (this.state !== "handshake") return;
      this.state = "open";
      this.handlers.open();
      return;
    }
    if (this.state !== "open") return this.fail("message before the handshake");
    if (!this.cipher) {
      if (bytes.length > MAX_ENVELOPE_BYTES) return this.fail("envelope over the size limit");
      this.handlers.envelope(bytes);
      return;
    }
    const plain = await this.cipher.open(bytes);
    if (this.state === "open") this.handlers.envelope(plain);
  }

  private fail(reason: string): void {
    if (this.state === "closed") return;
    try {
      this.socket.close();
    } catch {
      // already closing
    }
    this.finish(reason);
  }

  private finish(reason: string): void {
    if (this.state === "closed") return;
    this.state = "closed";
    this.handlers.closed(reason);
  }
}
