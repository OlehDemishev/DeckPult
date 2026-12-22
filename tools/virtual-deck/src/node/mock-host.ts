// A small stand-in for the host app (docs/LINK.md), for tests and for trying the virtual deck or a board by hand.
// Node only. Wi-Fi: WebSocket server on /deck, encrypted with per-deck link keys (or a plain test mode on loopback).
// USB: a serial device (a pseudo terminal from `deck --pty`, or a board's port), opened with Ping{seq 1}.
import { create, fromBinary, toBinary } from "@bufbuild/protobuf";
import { randomBytes, randomUUID } from "node:crypto";
import { createServer, type IncomingMessage, type Server } from "node:http";
import type { AddressInfo, Socket } from "node:net";
import { WebSocketServer, type WebSocket } from "ws";
import {
  type Envelope,
  EnvelopeSchema,
  ErrorCode,
  ErrorSchema,
  type Hello,
  HelloAckSchema,
  IconChunkSchema,
  IconRequestSchema,
  LayoutBeginSchema,
  LayoutCommitSchema,
  LayoutPageRequestSchema,
  LayoutPageSchema,
  type LayoutState,
  type Page,
  PingSchema,
  PongSchema,
  ProtocolVersion,
  Transport,
  WifiConfigSchema,
} from "../gen/deckpult_pb.js";
import type { Body, Layout } from "../deck.js";
import { ICON_CHUNK_BYTES } from "../icon.js";
import { SerialQueue } from "../link/bytes.js";
import { type LinkTiming, linkTiming, MAX_UNAUTHENTICATED_WIFI } from "../link/timing.js";
import { encodeUsbFrame, UsbFrameReader } from "../link/usb.js";
import {
  encodeHostHandshake,
  isDeviceId,
  isLoopbackUrl,
  LINK_KEY_BYTES,
  MAX_WIFI_PACKET,
  parseDeckHandshake,
  randomNonce,
  WIFI_PATH,
  WifiCipher,
} from "../link/wifi.js";
import { openSerial, type SerialStream } from "./serial.js";

export interface MockHostOptions {
  port?: number; // 0 (default) = any free port
  /** Address to listen on; default 127.0.0.1. The insecure mode allows loopback addresses only. */
  listen?: string;
  hostName?: string;
  hostId?: string;
  /** Sent page by page after the HelloAck on the deck's best link. */
  layout?: Layout;
  /** Decks allowed over Wi-Fi: device id -> 32-byte link key. Never logged. */
  keys?: Map<string, Uint8Array>;
  /** Plain envelopes over Wi-Fi, no handshake: a test mode for loopback only. */
  insecure?: boolean;
  /** After the HelloAck over USB, send each deck a WifiConfig for this server once (key from `keys` or a new one). */
  provision?: { ssid: string; password?: string; hostAddress?: string };
  timing?: Partial<LinkTiming>;
  onEnvelope?: (direction: "in" | "out", envelope: Envelope, transport: Transport) => void;
  /** Host events, and the deck's log text read from a serial port. */
  onLog?: (line: string) => void;
}

type Case = NonNullable<Body["case"]>;
const RULE_2 = new Set<Body["case"]>(["hello", "helloAck", "ping", "pong", "error"]);

/** One link to a deck, with the host's side of the session. */
export class HostLink {
  seq = 0;
  lastReceivedSeq = 0;
  lastReceivedAck = 0;
  hello: Hello | undefined;
  mismatch = false;
  closed = false;
  /** @internal */ timers: ReturnType<typeof setTimeout>[] = [];
  /** @internal */ idle: ReturnType<typeof setTimeout> | undefined;

  constructor(
    readonly transport: Transport,
    /** @internal */ readonly write: (envelope: Uint8Array) => void,
    /** @internal */ readonly end: () => void,
  ) {}

  get deviceId(): string | undefined {
    return this.hello?.deviceId;
  }

  get ready(): boolean {
    return !this.closed && this.hello !== undefined && !this.mismatch;
  }
}

export class MockHost {
  readonly hostId: string;
  readonly received: Envelope[] = [];
  readonly links: HostLink[] = [];

  private readonly timing: LinkTiming;
  private readonly keys: Map<string, Uint8Array>;
  private readonly wss: WebSocketServer;
  private unauthenticated = 0;
  private readonly sockets = new Set<WebSocket>();
  private readonly serials = new Set<SerialStream>();
  private readonly provisioned = new Set<string>();
  private unread: Envelope[] = [];
  private waiters: (() => void)[] = [];
  private lastHello: Hello | undefined;

  private constructor(
    private readonly server: Server,
    private readonly options: MockHostOptions,
  ) {
    this.hostId = options.hostId ?? randomUUID();
    this.timing = linkTiming(options.timing);
    this.keys = options.keys ?? new Map();
    this.wss = new WebSocketServer({ noServer: true, maxPayload: MAX_WIFI_PACKET });
    server.on("request", (_req, res) => res.writeHead(404).end());
    server.on("upgrade", (req: IncomingMessage, socket: Socket, head: Buffer) => this.upgrade(req, socket, head));
  }

  static start(options: MockHostOptions = {}): Promise<MockHost> {
    const listen = options.listen ?? "127.0.0.1";
    if (options.insecure && !isLoopbackUrl(`ws://${listen.includes(":") ? `[${listen}]` : listen}/`)) {
      return Promise.reject(new Error("the insecure mode listens on loopback addresses only"));
    }
    if (options.insecure && options.keys?.size) return Promise.reject(new Error("use either link keys or the insecure mode"));
    for (const [id, key] of options.keys ?? []) {
      if (!isDeviceId(id)) return Promise.reject(new Error(`invalid device id "${id}"`));
      if (key.length !== LINK_KEY_BYTES) return Promise.reject(new Error(`the link key of ${id} must be 32 bytes`));
    }
    return new Promise((resolve, reject) => {
      const server = createServer();
      server.once("error", reject);
      server.listen(options.port ?? 0, listen, () => resolve(new MockHost(server, options)));
    });
  }

  /** ws://<address>:<port>/deck */
  get url(): string {
    const { address, port } = this.server.address() as AddressInfo;
    const host = address === "0.0.0.0" || address === "::" ? "127.0.0.1" : address.includes(":") ? `[${address}]` : address;
    return `ws://${host}:${port}${WIFI_PATH}`;
  }

  get port(): number {
    return (this.server.address() as AddressInfo).port;
  }

  /** Hello of the deck (latest, from any link). */
  get hello(): Hello | undefined {
    return this.lastHello;
  }

  /** The link the host sends on: USB, then Bluetooth, then Wi-Fi. */
  get bestLink(): HostLink | undefined {
    return this.links.filter((l) => l.ready).sort((a, b) => a.transport - b.transport)[0];
  }

  /** Sends one envelope on the best link (or the given one) and returns its seq. */
  send(body: Body, link: HostLink | undefined = this.bestLink): number {
    if (!link) throw new Error("mock host: no deck connected");
    return this.sendOn(link, body);
  }

  /**
   * Sends LayoutBegin, every page and LayoutCommit. One large message at a time (docs/LINK.md rule 7): after each page
   * and after the commit a Ping follows, and the next message waits for an envelope that acknowledges the last one.
   * Resolves when the deck has handled the commit (an Error from it is in `received`).
   */
  async sendLayout(layout: Layout, link: HostLink | undefined = this.bestLink): Promise<void> {
    const { layoutId, revision, startPageId, rotation, wallpaper, transition, pages } = layout;
    this.send({
      case: "layoutBegin",
      value: create(LayoutBeginSchema, { layoutId, revision, startPageId, rotation, wallpaper, transition, pageCount: pages.length }),
    }, link);
    for (const [index, page] of pages.entries()) {
      await this.sendConfirmed({ case: "layoutPage", value: create(LayoutPageSchema, { revision, index, page }) }, link!);
    }
    await this.sendConfirmed({ case: "layoutCommit", value: create(LayoutCommitSchema, { revision }) }, link!);
  }

  /** Uploads one icon in chunks, each confirmed like a layout page. */
  async sendIcon(iconId: string, file: Uint8Array, link: HostLink | undefined = this.bestLink): Promise<void> {
    for (let offset = 0; offset < file.length; offset += ICON_CHUNK_BYTES) {
      const data = file.slice(offset, offset + ICON_CHUNK_BYTES);
      await this.sendConfirmed({ case: "iconChunk", value: create(IconChunkSchema, { iconId, offset, totalSize: file.length, data }) }, link!);
    }
  }

  /** Reads the deck's active layout back (docs/EDITOR.md, "Pull"). `state` is the deck's latest LayoutState. */
  async readLayout(state: LayoutState): Promise<Layout> {
    const { layoutId, revision, startPageId, rotation, wallpaper, transition, pageCount } = state;
    const pages: Page[] = [];
    for (let index = 0; index < pageCount; index++) {
      this.send({ case: "layoutPageRequest", value: create(LayoutPageRequestSchema, { revision, index }) });
      pages.push((await this.take("layoutPage")).body.value.page!);
    }
    return {
      layoutId,
      revision,
      startPageId,
      rotation,
      ...(wallpaper ? { wallpaper } : {}),
      ...(transition ? { transition } : {}),
      pages,
    };
  }

  /** Reads a stored icon back, chunk by chunk. */
  async readIcon(iconId: string): Promise<Uint8Array> {
    const chunks: Uint8Array[] = [];
    for (let offset = 0, total = 1; offset < total; ) {
      this.send({ case: "iconRequest", value: create(IconRequestSchema, { iconId, offset }) });
      const chunk = (await this.take("iconChunk")).body.value;
      if (chunk.offset !== offset || chunk.data.length === 0) throw new Error(`bad chunk for ${iconId} at ${offset}`);
      chunks.push(chunk.data);
      offset += chunk.data.length;
      total = chunk.totalSize;
    }
    return new Uint8Array(Buffer.concat(chunks));
  }

  private async sendConfirmed(body: Body, link: HostLink): Promise<void> {
    const seq = this.sendOn(link, body);
    this.sendOn(link, { case: "ping", value: create(PingSchema, { timestampMs: BigInt(Date.now()) }) });
    const deadline = Date.now() + this.timing.idleTimeoutMs;
    while (link.lastReceivedAck < seq) {
      if (link.closed) throw new Error("the link closed during the layout upload");
      await this.waitForChange(deadline, `no answer to message ${seq} within ${this.timing.idleTimeoutMs} ms`);
    }
  }

  /** Resolves with the oldest not yet taken envelope of the given kind (waits for it if needed). */
  async take<C extends Case>(kind: C, timeoutMs = 2000): Promise<Envelope & { body: Extract<Body, { case: C }> }> {
    const deadline = Date.now() + timeoutMs;
    for (;;) {
      const index = this.unread.findIndex((e) => e.body.case === kind);
      if (index >= 0) return this.unread.splice(index, 1)[0] as Envelope & { body: Extract<Body, { case: C }> };
      await this.waitForChange(deadline, `no ${kind} within ${timeoutMs} ms`);
    }
  }

  /** Waits until a ready link over `transport` exists. */
  async waitForLink(transport: Transport, timeoutMs = 2000): Promise<HostLink> {
    const deadline = Date.now() + timeoutMs;
    for (;;) {
      const link = this.links.find((l) => l.transport === transport && l.ready);
      if (link) return link;
      await this.waitForChange(deadline, `no ${Transport[transport]} link within ${timeoutMs} ms`);
    }
  }

  /** Kinds of the envelopes received but not taken yet. */
  pending(): Case[] {
    return this.unread.flatMap((e) => (e.body.case ? [e.body.case] : []));
  }

  /** Drops every Wi-Fi link (the deck sees a lost connection). */
  disconnect(): void {
    for (const link of this.links.filter((l) => l.transport === Transport.WIFI)) this.drop(link, "disconnect()");
  }

  /** Opens a deck's serial port (e.g. the path printed by `deck --pty`) and starts a USB session on it. */
  async openSerial(path: string): Promise<HostLink> {
    const serial = await openSerial(path);
    this.serials.add(serial);
    const usb = this.attachUsb(
      (bytes) => serial.write(bytes),
      () => {
        this.serials.delete(serial);
        void serial.close();
      },
    );
    serial.onData((bytes) => usb.push(bytes));
    serial.onClose((reason) => this.drop(usb.link, reason));
    this.log(`usb: opened ${path}`);
    return usb.link;
  }

  /**
   * A USB link over any byte stream: `write` gets frames, `push` takes the deck's bytes (frames and log text).
   * Starts the opening at once: Ping{seq 1} every second until Hello; no valid Hello within 5 s ends the link, and
   * `closed` is called (the app then leaves the port alone until it is plugged in again).
   */
  attachUsb(write: (bytes: Uint8Array) => void, closed: () => void = () => {}): { link: HostLink; push(bytes: Uint8Array): void } {
    const link = new HostLink(Transport.USB, (e) => write(encodeUsbFrame(e)), closed);
    this.links.push(link);
    let text = "";
    const reader = new UsbFrameReader({
      envelope: (bytes) => this.receiveOn(link, bytes),
      text: (bytes) => {
        text += new TextDecoder().decode(bytes, { stream: true });
        const lines = text.split("\n");
        text = lines.pop()!;
        for (const line of lines) if (line.trim()) this.log(`deck log: ${line.trimEnd()}`);
      },
    });
    const ping = () => {
      if (link.hello || link.closed) return;
      link.seq = 0; // every opening Ping carries seq 1
      this.sendOn(link, { case: "ping", value: create(PingSchema, { timestampMs: BigInt(Date.now()) }) });
    };
    ping();
    link.timers.push(setInterval(ping, this.timing.usbOpenPingMs));
    link.timers.push(
      setTimeout(() => {
        if (!link.hello) this.drop(link, `no Hello within ${this.timing.usbHelloTimeoutMs} ms; leaving the port alone`);
      }, this.timing.usbHelloTimeoutMs),
    );
    return { link, push: (bytes) => reader.push(bytes) };
  }

  async close(): Promise<void> {
    for (const link of [...this.links]) this.drop(link, "host closing");
    for (const socket of this.sockets) socket.terminate();
    await Promise.all([...this.serials].map((s) => s.close()));
    this.wss.close();
    this.server.closeAllConnections();
    await new Promise<void>((resolve) => this.server.close(() => resolve()));
  }

  // ---- Wi-Fi ----

  private upgrade(req: IncomingMessage, socket: Socket, head: Buffer): void {
    const refuse = (status: number) => {
      socket.end(`HTTP/1.1 ${status} ${status === 403 ? "Forbidden" : status === 404 ? "Not Found" : "Service Unavailable"}\r\nConnection: close\r\nContent-Length: 0\r\n\r\n`);
    };
    if (req.headers.origin !== undefined) return refuse(403); // a web page in a browser
    if (req.url !== WIFI_PATH) return refuse(404);
    if (this.unauthenticated >= MAX_UNAUTHENTICATED_WIFI) return refuse(503);
    this.unauthenticated++;
    this.wss.handleUpgrade(req, socket, head, (ws) => this.wifiConnection(ws));
  }

  private wifiConnection(ws: WebSocket): void {
    this.sockets.add(ws);
    const queue = new SerialQueue();
    let state: "handshake" | "auth" | "open" | "closed" = this.options.insecure ? "auth" : "handshake";
    let deviceId = "";
    let cipher: WifiCipher | undefined;
    let link: HostLink | undefined;
    const authTimer = setTimeout(() => end("not authenticated in time"), this.timing.wifiAuthTimeoutMs);

    const end = (reason: string) => {
      if (state === "closed") return;
      if (state !== "open") this.unauthenticated--;
      state = "closed";
      clearTimeout(authTimer);
      ws.terminate(); // no reason to the other side
      this.sockets.delete(ws);
      if (link) this.drop(link, reason);
      else this.log(`wifi: connection refused (${reason})`);
    };

    const handle = async (data: Buffer, isBinary: boolean) => {
      if (state === "closed") return;
      if (!isBinary) return end("text message");
      const bytes = new Uint8Array(data);
      if (state === "handshake") {
        const hs = parseDeckHandshake(bytes);
        deviceId = hs.deviceId;
        const nonceHost = randomNonce();
        // An unknown deck gets the same answer as a known one; it fails at its first packet.
        const key = this.keys.get(deviceId);
        if (key) cipher = await WifiCipher.create("host", key, deviceId, hs.nonceDeck, nonceHost);
        if ((state as string) !== "handshake") return; // ended while deriving keys
        ws.send(encodeHostHandshake(nonceHost));
        state = "auth";
        return;
      }
      let plain: Uint8Array;
      if (this.options.insecure) plain = bytes;
      else if (!cipher) return end(`unknown deck ${deviceId}`);
      else plain = await cipher.open(bytes);
      if ((state as string) === "closed") return; // ended while decrypting
      if (state === "auth") {
        // Authenticated when the first packet decrypts; it must be Hello with the same device id.
        const envelope = fromBinary(EnvelopeSchema, plain);
        if (envelope.body.case !== "hello") return end("first packet is not Hello");
        if (!this.options.insecure && envelope.body.value.deviceId !== deviceId) return end("Hello with another device id");
        state = "open";
        this.unauthenticated--;
        clearTimeout(authTimer);
        const id = envelope.body.value.deviceId;
        for (const old of this.links.filter((l) => l.transport === Transport.WIFI && l.deviceId === id)) {
          this.drop(old, "replaced by a new Wi-Fi link");
        }
        link = new HostLink(Transport.WIFI, (e) => this.wifiSend(ws, cipher, e, end), () => end("closed by the host"));
        this.links.push(link);
        this.log(`wifi: ${id} authenticated`);
      }
      if (link) this.receiveOn(link, plain);
    };

    ws.on("message", (data: Buffer, isBinary: boolean) => {
      void queue.run(() => handle(data, isBinary)).catch((error: unknown) => end((error as Error).message));
    });
    ws.on("error", (error) => end(error.message));
    // In the queue: messages that arrived before the close may still wait for decryption and count.
    ws.on("close", () => void queue.run(async () => end("connection closed")));
  }

  private wifiSend(ws: WebSocket, cipher: WifiCipher | undefined, envelope: Uint8Array, end: (reason: string) => void): void {
    if (!cipher) {
      ws.send(envelope);
      return;
    }
    cipher.seal(envelope).then(
      (packet) => ws.readyState === ws.OPEN && ws.send(packet),
      (error: unknown) => end((error as Error).message),
    );
  }

  // ---- session (the same on every transport) ----

  private sendOn(link: HostLink, body: Body): number {
    const envelope = create(EnvelopeSchema, { seq: ++link.seq, ack: link.lastReceivedSeq, body });
    this.options.onEnvelope?.("out", envelope, link.transport);
    link.write(toBinary(EnvelopeSchema, envelope));
    return envelope.seq;
  }

  private receiveOn(link: HostLink, bytes: Uint8Array): void {
    if (link.closed) return;
    let envelope: Envelope;
    try {
      envelope = fromBinary(EnvelopeSchema, bytes);
    } catch {
      this.sendOn(link, { case: "error", value: create(ErrorSchema, { code: ErrorCode.UNEXPECTED_MESSAGE, message: "cannot decode Envelope" }) });
      return;
    }
    link.lastReceivedSeq = envelope.seq;
    link.lastReceivedAck = envelope.ack;
    clearTimeout(link.idle);
    link.idle = setTimeout(() => this.drop(link, `nothing valid for ${this.timing.idleTimeoutMs} ms`), this.timing.idleTimeoutMs);
    this.received.push(envelope);
    this.unread.push(envelope);
    this.options.onEnvelope?.("in", envelope, link.transport);
    this.handle(link, envelope);
    for (const wake of this.waiters.splice(0)) wake();
  }

  private handle(link: HostLink, { seq, body }: Envelope): void {
    const error = (message: string) =>
      this.sendOn(link, { case: "error", value: create(ErrorSchema, { code: ErrorCode.UNEXPECTED_MESSAGE, message, inReplyTo: seq }) });
    if ((!link.hello || link.mismatch) && !RULE_2.has(body.case)) {
      return void error(`${link.mismatch ? "protocol version mismatch" : "expected hello"}, got ${body.case ?? "empty body"}`);
    }
    switch (body.case) {
      case "hello": {
        const hello = body.value;
        if (!isDeviceId(hello.deviceId)) return void error(`device_id "${hello.deviceId}" is not dp- and 12 hex digits`);
        if (link.hello && link.hello.deviceId !== hello.deviceId) return this.drop(link, "another device id on the same link");
        const first = !link.hello;
        link.hello = hello;
        this.lastHello = hello;
        link.mismatch = hello.protocolVersion !== ProtocolVersion.CURRENT;
        this.sendOn(link, {
          case: "helloAck",
          value: create(HelloAckSchema, {
            protocolVersion: ProtocolVersion.CURRENT,
            hostName: this.options.hostName ?? "mock-host",
            appVersion: "0.0.0-mock",
            hostId: this.hostId,
          }),
        });
        if (first) {
          link.timers.push(
            setInterval(() => this.sendOn(link, { case: "ping", value: create(PingSchema, { timestampMs: BigInt(Date.now()) }) }), this.timing.pingIntervalMs),
          );
        }
        this.log(`${Transport[link.transport].toLowerCase()}: ${hello.deviceId} (${hello.boardId}) ${link.mismatch ? `speaks protocol ${hello.protocolVersion}` : "connected"}`);
        if (link.mismatch) return;
        if (link.transport === Transport.USB) this.provision(link, hello.deviceId);
        if (this.options.layout && link === this.bestLink) {
          this.sendLayout(this.options.layout, link).catch((e: unknown) => this.log(`layout: ${(e as Error).message}`));
        }
        return;
      }
      case "ping":
        this.sendOn(link, { case: "pong", value: create(PongSchema, { timestampMs: body.value.timestampMs }) });
        return;
      default:
        return; // kept in `received`; tests take() them
    }
  }

  private provision(link: HostLink, deviceId: string): void {
    const p = this.options.provision;
    if (!p || this.provisioned.has(deviceId)) return;
    this.provisioned.add(deviceId);
    let key = this.keys.get(deviceId);
    if (!key) this.keys.set(deviceId, (key = new Uint8Array(randomBytes(LINK_KEY_BYTES))));
    const { address } = this.server.address() as AddressInfo;
    const hostAddress = p.hostAddress ?? (address === "0.0.0.0" || address === "::" ? "127.0.0.1" : address);
    this.sendOn(link, {
      case: "wifiConfig",
      value: create(WifiConfigSchema, { ssid: p.ssid, password: p.password ?? "", hostId: this.hostId, linkKey: key, hostAddress, port: this.port }),
    });
    this.log(`usb: sent WifiConfig for "${p.ssid}" to ${deviceId}`);
  }

  private drop(link: HostLink, reason: string): void {
    if (link.closed) return;
    link.closed = true;
    for (const t of link.timers) clearTimeout(t);
    clearTimeout(link.idle);
    this.links.splice(this.links.indexOf(link), 1);
    this.log(`${Transport[link.transport].toLowerCase()}: link ${link.deviceId ?? ""} dropped (${reason})`);
    link.end();
    for (const wake of this.waiters.splice(0)) wake();
  }

  private log(line: string): void {
    this.options.onLog?.(line);
  }

  private async waitForChange(deadline: number, message: string): Promise<void> {
    const left = deadline - Date.now();
    if (left <= 0) throw new Error(`mock host: ${message}`);
    await new Promise<void>((resolve) => {
      const timer = setTimeout(resolve, left);
      this.waiters.push(() => {
        clearTimeout(timer);
        resolve();
      });
    });
  }
}
