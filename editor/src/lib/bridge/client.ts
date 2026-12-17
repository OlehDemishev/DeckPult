// The editor's side of the bridge: requests with ids, answers in any order, events. Knows two transports (WKWebView,
// WebView2) and falls back to the built-in mock app in a plain browser.
import { BridgeError, type ErrorCode, type EventName, type Events, type Method, type Methods } from "./types";

export interface Transport {
  readonly kind: "macos" | "windows" | "mock";
  send(text: string): void;
  /** Called with every message from the app (a JSON text, or an already parsed object on WebView2). */
  listen(handler: (message: unknown) => void): void;
}

interface WebKitWindow {
  webkit?: { messageHandlers?: { deckpult?: { postMessage(text: string): void } } };
  chrome?: { webview?: { postMessage(text: string): void; addEventListener(type: "message", cb: (e: { data: unknown }) => void): void } };
  deckpultReceive?: (text: string) => void;
}

/** The app's transport, if the editor runs inside one of the apps. */
export function nativeTransport(win: Window = window): Transport | null {
  const w = win as unknown as WebKitWindow;
  const handler = w.webkit?.messageHandlers?.deckpult;
  if (handler) {
    return {
      kind: "macos",
      send: (text) => handler.postMessage(text),
      listen: (cb) => {
        w.deckpultReceive = (text: string) => cb(text);
      },
    };
  }
  const webview = w.chrome?.webview;
  if (webview) {
    return {
      kind: "windows",
      send: (text) => webview.postMessage(text),
      listen: (cb) => webview.addEventListener("message", (e) => cb(e.data)),
    };
  }
  return null;
}

const KNOWN_CODES = new Set<ErrorCode>([
  "bad_request", "unknown_method", "not_found", "invalid_layout", "invalid_icon", "storage", "busy",
]);

type Handler<E extends EventName> = (params: Events[E]) => void;

export class Bridge {
  private nextId = 1;
  private readonly pending = new Map<number, { resolve(v: unknown): void; reject(e: BridgeError): void; timer: ReturnType<typeof setTimeout> }>();
  private readonly handlers = new Map<EventName, Set<Handler<EventName>>>();
  private infoAnswered = false;

  constructor(
    readonly transport: Transport,
    private readonly timeoutMs = 30_000,
  ) {
    transport.listen((m) => this.receive(m));
  }

  request<M extends Method>(method: M, params: Methods[M]["params"]): Promise<Methods[M]["result"]> {
    const id = this.nextId++;
    const text = JSON.stringify({ id, method, params });
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.pending.delete(id);
        reject(new BridgeError("no_answer", method));
      }, this.timeoutMs);
      this.pending.set(id, {
        resolve: (v) => {
          if (method === "app.info") this.infoAnswered = true;
          resolve(v as Methods[M]["result"]);
        },
        reject,
        timer,
      });
      try {
        this.transport.send(text);
      } catch (e) {
        clearTimeout(timer);
        this.pending.delete(id);
        reject(new BridgeError("no_answer", String(e)));
      }
    });
  }

  on<E extends EventName>(event: E, handler: Handler<E>): () => void {
    let set = this.handlers.get(event);
    if (!set) this.handlers.set(event, (set = new Set()));
    set.add(handler as Handler<EventName>);
    return () => set.delete(handler as Handler<EventName>);
  }

  private receive(message: unknown) {
    let m: unknown = message;
    if (typeof m === "string") {
      try {
        m = JSON.parse(m);
      } catch {
        return;
      }
    }
    if (!m || typeof m !== "object") return;
    const msg = m as { id?: unknown; result?: unknown; error?: { code?: unknown; detail?: unknown }; event?: unknown; params?: unknown };
    if (typeof msg.id === "number") {
      const p = this.pending.get(msg.id);
      if (!p) return;
      this.pending.delete(msg.id);
      clearTimeout(p.timer);
      if (msg.error) {
        const code = KNOWN_CODES.has(msg.error.code as ErrorCode) ? (msg.error.code as ErrorCode) : "bad_request";
        p.reject(new BridgeError(code, typeof msg.error.detail === "string" ? msg.error.detail : undefined));
      } else p.resolve(msg.result ?? {});
      return;
    }
    if (typeof msg.event === "string") {
      // Events before app.info was answered are dropped (the editor asks for the state first).
      if (!this.infoAnswered) return;
      const set = this.handlers.get(msg.event as EventName);
      if (set) for (const h of set) h((msg.params ?? {}) as Events[EventName]);
    }
  }
}
