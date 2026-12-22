// Loopback WebSocket client connecting plugin-host to the native DeckPult host app (D-060).
import type { HostToPluginMessage, PluginToHostMessage } from "./sdk.js";
import type { PluginRuntime } from "./host.js";

export interface BridgeClientOptions {
  port: number;
  token: string;
  reconnectMs?: number;
  /** Failed connection attempts in a row before `onGiveUp`. Port and token belong to one run of the app. */
  maxAttempts?: number;
  onGiveUp?: () => void;
}

export class PluginBridgeClient {
  private ws: WebSocket | null = null;
  private closed = false;
  private failures = 0;
  private retryTimer: ReturnType<typeof setTimeout> | undefined;

  constructor(
    private readonly runtime: PluginRuntime,
    private readonly opts: BridgeClientOptions,
  ) {}

  start(): void {
    this.closed = false;
    this.connect();
  }

  stop(): void {
    this.closed = true;
    clearTimeout(this.retryTimer);
    if (this.ws) {
      try {
        this.ws.close();
      } catch {
        // ignore close errors
      }
      this.ws = null;
    }
  }

  send(msg: PluginToHostMessage): void {
    if (this.ws && this.ws.readyState === WebSocket.OPEN) {
      this.ws.send(JSON.stringify(msg));
    }
  }

  private connect(): void {
    if (this.closed) return;
    const url = `ws://127.0.0.1:${this.opts.port}/`;
    const ws = new WebSocket(url);
    this.ws = ws;

    ws.addEventListener("open", () => {
      this.send({
        event: "register",
        token: this.opts.token,
        plugins: this.runtime.manifests(),
      });
    });

    ws.addEventListener("message", (ev) => {
      if (typeof ev.data !== "string") return;
      try {
        const parsed = JSON.parse(ev.data) as HostToPluginMessage;
        if (parsed && typeof parsed.event === "string") {
          // Only an accepted registration counts as success: a refused token must not be retried forever.
          if (parsed.event === "registered") this.failures = 0;
          void this.runtime.handleMessage(parsed);
        }
      } catch {
        // drop malformed frames
      }
    });

    let ended = false;
    const onEnd = () => {
      if (ended) return;
      ended = true;
      if (this.ws === ws) this.ws = null;
      if (this.closed) return;
      this.failures += 1;
      if (this.failures >= (this.opts.maxAttempts ?? 10)) {
        this.closed = true;
        this.opts.onGiveUp?.();
        return;
      }
      this.retryTimer = setTimeout(() => this.connect(), this.opts.reconnectMs ?? 1500);
    };
    ws.addEventListener("close", onEnd);
    // Some versions of Node.js (seen: 22.23.5) send no "close" after a connection that failed. An error is always the end.
    ws.addEventListener("error", onEnd);
  }
}
