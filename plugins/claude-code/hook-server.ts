// The local HTTP endpoint Claude Code's hooks post to. Every request needs the secret from a file that only this user
// can read: any web page can send a POST to 127.0.0.1, and a "tool request" it made up would end up on the deck.
import { randomBytes, timingSafeEqual } from "node:crypto";
import { chmod, mkdir, rename, writeFile } from "node:fs/promises";
import { createServer, type IncomingMessage, type Server, type ServerResponse } from "node:http";
import { homedir } from "node:os";
import { dirname, join } from "node:path";
import type { Agent } from "./agents.js";

export const HOOK_HEADER = "x-deckpult-token";
/** A hook's input carries the whole tool input, for a file write the complete file. */
export const MAX_HOOK_BODY = 1024 * 1024;

export const DEFAULT_HOOK_PORT = 47832;

/**
 * One header line, read by `curl -H @file`, so the secret is neither in Claude's settings nor in a process list.
 * A port of its own gets a file of its own: a second copy of DeckPult (a developer build next to the installed app)
 * on another port must not replace the secret that the first one's hooks send.
 */
export function defaultSecretFile(port: number = DEFAULT_HOOK_PORT, home: string = homedir()): string {
  return join(home, ".deckpult", secretFileName(port));
}

/** Keep in step with `editor/src/lib/host/claude-hook.ts`. */
export function secretFileName(port: number): string {
  return port === DEFAULT_HOOK_PORT ? "claude-hook.header" : `claude-hook-${port}.header`;
}

export type HookHandler = (kind: string, body: Record<string, unknown>, aborted: AbortSignal, agent: Agent) => Promise<object>;

export interface HookServer {
  readonly port: number;
  close(): Promise<void>;
}

export const HOOK_KINDS = new Set(["permission", "pre-tool", "post-tool", "prompt", "idle", "notification", "stop"]);

/**
 * Binds to 127.0.0.1 and writes a new secret. Rejects when the port is taken; the secret file is then untouched.
 * `secretFile` is a path or names one for the bound port (default: the file for that port in `~/.deckpult`).
 */
export async function startHookServer(
  port: number,
  handler: HookHandler,
  secretFile: string | ((boundPort: number) => string) = (p) => defaultSecretFile(p),
): Promise<HookServer> {
  const secret = randomBytes(32).toString("hex");
  let boundPort = port;
  const server = createServer((req, res) => {
    // A client that hangs up in the middle of a request rejects here; that must not end the process.
    handle(req, res, secret, boundPort, handler).catch(() => res.destroy());
  });
  server.maxConnections = 64;
  server.headersTimeout = 5_000;
  server.requestTimeout = 10_000;
  await new Promise<void>((resolve, reject) => {
    server.once("error", reject);
    server.listen(port, "127.0.0.1", () => {
      server.off("error", reject);
      resolve();
    });
  });
  server.on("error", () => {});
  const address = server.address();
  if (address && typeof address === "object") boundPort = address.port;
  try {
    await writeSecret(typeof secretFile === "string" ? secretFile : secretFile(boundPort), secret);
  } catch (e) {
    await closeServer(server);
    throw e;
  }
  return { port: boundPort, close: () => closeServer(server) };
}

function closeServer(server: Server): Promise<void> {
  return new Promise((resolve) => {
    server.close(() => resolve());
    // Answers already written are on their way; idle and half-open connections are not worth waiting for.
    setTimeout(() => server.closeAllConnections(), 200).unref();
  });
}

async function writeSecret(file: string, secret: string): Promise<void> {
  const dir = dirname(file);
  await mkdir(dir, { recursive: true, mode: 0o700 });
  const temp = `${file}.${randomBytes(4).toString("hex")}.tmp`;
  await writeFile(temp, `X-DeckPult-Token: ${secret}\n`, { mode: 0o600, flag: "wx" });
  await chmod(temp, 0o600);
  await rename(temp, file);
}

function sameSecret(given: string | string[] | undefined, secret: string): boolean {
  if (typeof given !== "string") return false;
  const a = Buffer.from(given);
  const b = Buffer.from(secret);
  return a.length === b.length && timingSafeEqual(a, b);
}

async function handle(req: IncomingMessage, res: ServerResponse, secret: string, port: number, handler: HookHandler): Promise<void> {
  const refuse = (status: number) => {
    res.writeHead(status, { connection: "close" }).end();
    req.resume();
  };
  // Browsers always send Origin with a cross-site POST, and a rebound DNS name shows in Host. Hooks send neither.
  const host = req.headers.host;
  if (req.headers.origin !== undefined || (host !== `127.0.0.1:${port}` && host !== `localhost:${port}`)) return refuse(403);
  if (!sameSecret(req.headers[HOOK_HEADER], secret)) return refuse(403);

  // `/hook/<kind>` is Claude Code; the other agents name themselves in the path.
  const [, agent = "claude", kind] = /^\/hook\/(?:(codex|antigravity)\/)?([a-z-]+)$/.exec(req.url ?? "") ?? [];
  if (req.method !== "POST" || !kind || !HOOK_KINDS.has(kind)) return refuse(404);
  if (Number(req.headers["content-length"] ?? 0) > MAX_HOOK_BODY) return refuse(413);

  const chunks: Buffer[] = [];
  let size = 0;
  for await (const chunk of req as AsyncIterable<Buffer>) {
    size += chunk.length;
    if (size > MAX_HOOK_BODY) return refuse(413);
    chunks.push(chunk);
  }
  let body: unknown;
  try {
    body = size ? JSON.parse(Buffer.concat(chunks).toString("utf8")) : {};
  } catch {
    return refuse(400);
  }
  if (!body || typeof body !== "object" || Array.isArray(body)) return refuse(400);

  const gone = new AbortController();
  res.on("close", () => gone.abort());
  const answer = await handler(kind, body as Record<string, unknown>, gone.signal, agent as Agent);
  if (res.destroyed) return;
  res.writeHead(200, { "content-type": "application/json", connection: "close" }).end(JSON.stringify(answer));
}
