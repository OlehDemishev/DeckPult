// A tiny stand-in for the host app, for tests and for trying the CLI by hand. Node only; listens on 127.0.0.1 only.
import { create, fromBinary, toBinary } from "@bufbuild/protobuf";
import { WebSocketServer, type WebSocket } from "ws";
import type { AddressInfo } from "node:net";
import {
  type Envelope,
  EnvelopeSchema,
  type Hello,
  HelloAckSchema,
  LayoutBeginSchema,
  LayoutCommitSchema,
  LayoutPageSchema,
  PongSchema,
  ProtocolVersion,
} from "../gen/deckpult_pb.js";
import type { Body, Layout } from "../deck.js";

export interface MockHostOptions {
  port?: number; // 0 (default) = any free port
  hostName?: string;
  /** Sent page by page right after the HelloAck. */
  layout?: Layout;
  onEnvelope?: (direction: "in" | "out", envelope: Envelope) => void;
}

type Case = NonNullable<Body["case"]>;

export class MockHost {
  /** Hello of the connected deck. */
  hello: Hello | undefined;
  readonly received: Envelope[] = [];

  private socket: WebSocket | undefined;
  private seq = 0;
  private lastReceivedSeq = 0;
  private unread: Envelope[] = [];
  private waiters: (() => void)[] = [];

  private constructor(
    private readonly server: WebSocketServer,
    private readonly options: MockHostOptions,
  ) {
    server.on("connection", (socket) => {
      this.socket?.close();
      this.socket = socket;
      this.seq = 0;
      this.lastReceivedSeq = 0;
      socket.on("message", (data, isBinary) => {
        if (isBinary) this.receive(fromBinary(EnvelopeSchema, new Uint8Array(data as Buffer)));
      });
    });
  }

  static start(options: MockHostOptions = {}): Promise<MockHost> {
    return new Promise((resolve, reject) => {
      const server = new WebSocketServer({ host: "127.0.0.1", port: options.port ?? 0 });
      server.once("listening", () => resolve(new MockHost(server, options)));
      server.once("error", reject);
    });
  }

  get url(): string {
    return `ws://127.0.0.1:${(this.server.address() as AddressInfo).port}`;
  }

  /** Sends one envelope to the connected deck and returns its seq. */
  send(body: Body): number {
    const envelope = create(EnvelopeSchema, { seq: ++this.seq, ack: this.lastReceivedSeq, body });
    this.options.onEnvelope?.("out", envelope);
    this.socket?.send(toBinary(EnvelopeSchema, envelope));
    return envelope.seq;
  }

  /** Sends LayoutBegin, every page and LayoutCommit. */
  sendLayout(layout: Layout): void {
    const { layoutId, revision, startPageId, pages } = layout;
    this.send({ case: "layoutBegin", value: create(LayoutBeginSchema, { layoutId, revision, startPageId, pageCount: pages.length }) });
    pages.forEach((page, index) => this.send({ case: "layoutPage", value: create(LayoutPageSchema, { revision, index, page }) }));
    this.send({ case: "layoutCommit", value: create(LayoutCommitSchema, { revision }) });
  }

  /** Resolves with the oldest not yet taken envelope of the given kind (waits for it if needed). */
  async take<C extends Case>(kind: C, timeoutMs = 2000): Promise<Envelope & { body: Extract<Body, { case: C }> }> {
    const deadline = Date.now() + timeoutMs;
    for (;;) {
      const index = this.unread.findIndex((e) => e.body.case === kind);
      if (index >= 0) return this.unread.splice(index, 1)[0] as Envelope & { body: Extract<Body, { case: C }> };
      const left = deadline - Date.now();
      if (left <= 0) throw new Error(`mock host: no ${kind} within ${timeoutMs} ms`);
      await new Promise<void>((resolve) => {
        const timer = setTimeout(resolve, left);
        this.waiters.push(() => {
          clearTimeout(timer);
          resolve();
        });
      });
    }
  }

  /** Kinds of the envelopes received but not taken yet. */
  pending(): Case[] {
    return this.unread.flatMap((e) => (e.body.case ? [e.body.case] : []));
  }

  /** Drops the current link (the deck sees a lost connection). */
  disconnect(): void {
    this.socket?.close();
    this.socket = undefined;
  }

  close(): Promise<void> {
    for (const client of this.server.clients) client.terminate();
    return new Promise((resolve) => this.server.close(() => resolve()));
  }

  private receive(envelope: Envelope): void {
    this.lastReceivedSeq = envelope.seq;
    this.received.push(envelope);
    this.unread.push(envelope);
    this.options.onEnvelope?.("in", envelope);
    const { body } = envelope;
    if (body.case === "hello") {
      this.hello = body.value;
      this.send({
        case: "helloAck",
        value: create(HelloAckSchema, {
          protocolVersion: ProtocolVersion.CURRENT,
          hostName: this.options.hostName ?? "mock-host",
          appVersion: "0.0.0-mock",
        }),
      });
      if (this.options.layout) this.sendLayout(this.options.layout);
    } else if (body.case === "ping") {
      this.send({ case: "pong", value: create(PongSchema, { timestampMs: body.value.timestampMs }) });
    }
    for (const wake of this.waiters.splice(0)) wake();
  }
}
