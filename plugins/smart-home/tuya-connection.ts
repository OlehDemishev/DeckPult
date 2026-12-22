// One TCP connection to one Tuya device: session key, commands, and the changes the device reports by itself.
import { randomBytes, timingSafeEqual } from "node:crypto";
import { connect, type Socket } from "node:net";
import {
  CMD, controlMessage, decodeFrame, dpsOf, encodeFrame, FrameReader, namedQueryMessage, proof, queryMessage, sessionKey,
  type Dps, type RawFrame, type TuyaVersion,
} from "./tuya-protocol.js";

export type TuyaProblem = "unreachable" | "wrong_key" | "no_answer";

/** Its message never holds a key or a payload: it goes to the log. */
export class TuyaError extends Error {
  constructor(readonly problem: TuyaProblem, detail: string = problem) {
    super(detail);
  }
}

export interface TuyaTarget {
  id: string;
  ip: string;
  localKey: string;
  version: TuyaVersion;
  port?: number;
}

export interface TuyaConnection {
  query(): Promise<Dps>;
  set(dps: Dps): Promise<void>;
  close(): void;
}

export interface TuyaHandlers {
  /** The device reported data points: an answer, or a change made elsewhere. */
  onDps(dps: Dps): void;
  /** The connection ended without `close()`. */
  onClose(): void;
}

export interface TuyaTiming {
  answerMs?: number;
  heartbeatMs?: number;
}

interface Waiting {
  accepts(cmd: number, payload: Buffer, dps: Dps | null): boolean;
  resolve(answer: { code: number; payload: Buffer; dps: Dps | null }): void;
  reject(e: Error): void;
}

const seconds = () => Math.floor(Date.now() / 1000);

export async function openTuya(to: TuyaTarget, on: TuyaHandlers, timing: TuyaTiming = {}): Promise<TuyaConnection> {
  const answerMs = timing.answerMs ?? 4000;
  const heartbeatMs = timing.heartbeatMs ?? 10_000;
  const localKey = Buffer.from(to.localKey, "utf8");
  if (localKey.length !== 16) throw new TuyaError("wrong_key", "a local key has 16 characters");
  let key: Buffer = localKey;
  let seq = 1;
  let waiting: Waiting | undefined;
  let ended = false;
  let ready = false;
  let unreadable = false;
  /** A message from the device made sense, so key and version are right. */
  let understood = false;
  let lastHeard = Date.now();
  let beat: ReturnType<typeof setInterval> | undefined;
  const reader = new FrameReader();
  const socket: Socket = connect({ host: to.ip, port: to.port ?? 6668 });
  socket.setNoDelay(true);

  function end(e: Error) {
    if (ended) return;
    ended = true;
    clearInterval(beat);
    socket.destroy();
    waiting?.reject(e);
    if (ready) on.onClose();
  }

  function receive(frame: RawFrame) {
    lastHeard = Date.now();
    let message: { code: number; payload: Buffer };
    try {
      message = decodeFrame(to.version, key, frame);
    } catch {
      unreadable = true; // Wrong key or wrong version; the one waiting gives up in its own time.
      return;
    }
    understood = true;
    const dps = dpsOf(message.payload);
    if (dps && ready) on.onDps(dps);
    if (waiting?.accepts(frame.cmd, message.payload, dps)) waiting.resolve({ ...message, dps });
  }

  await new Promise<void>((resolve, reject) => {
    const timer = setTimeout(() => {
      socket.destroy();
      reject(new TuyaError("unreachable", "no connection"));
    }, answerMs);
    socket.once("connect", () => (clearTimeout(timer), resolve()));
    socket.once("error", (e: NodeJS.ErrnoException) => (clearTimeout(timer), reject(new TuyaError("unreachable", e.code ?? "no connection"))));
  });
  socket.on("error", () => end(new TuyaError("unreachable", "connection lost")));
  socket.on("close", () => end(new TuyaError(understood ? "unreachable" : "wrong_key", "the device closed the connection")));
  socket.on("data", (chunk) => reader.push(chunk).forEach(receive));

  const send = (cmd: number, payload: Uint8Array | string) => socket.write(encodeFrame(to.version, key, seq++, cmd, payload));

  /** One at a time: answers do not reliably say which question they belong to. */
  let queue: Promise<unknown> = Promise.resolve();
  function ask(cmd: number, payload: Uint8Array | string, accepts: Waiting["accepts"]) {
    const run = () =>
      new Promise<{ code: number; payload: Buffer; dps: Dps | null }>((resolve, reject) => {
        if (ended) return reject(new TuyaError("unreachable", "connection closed"));
        const done = () => (clearTimeout(timer), (waiting = undefined));
        const timer = setTimeout(() => (done(), reject(new TuyaError(unreadable ? "wrong_key" : "no_answer"))), answerMs);
        waiting = { accepts, resolve: (a) => (done(), resolve(a)), reject: (e) => (done(), reject(e)) };
        send(cmd, payload);
      });
    const answer = queue.then(run);
    queue = answer.catch(() => undefined);
    return answer;
  }

  if (to.version !== "3.3") {
    try {
      const ours = randomBytes(16);
      const { payload } = await ask(CMD.sessionStart, ours, (cmd) => cmd === CMD.sessionResponse);
      if (payload.length < 48 || !timingSafeEqual(payload.subarray(16, 48), proof(localKey, ours))) throw new TuyaError("wrong_key");
      const theirs = Buffer.from(payload.subarray(0, 16));
      send(CMD.sessionFinish, proof(localKey, theirs));
      key = sessionKey(to.version, localKey, ours, theirs);
    } catch (e) {
      end(e as Error);
      throw e;
    }
  }
  ready = true;
  beat = setInterval(() => {
    if (Date.now() - lastHeard > heartbeatMs * 3) end(new TuyaError("no_answer", "the device went silent"));
    else send(CMD.heartbeat, to.version === "3.3" ? JSON.stringify({ gwId: to.id, devId: to.id }) : "{}");
  }, heartbeatMs);

  let named = false;
  return {
    async query() {
      if (!named) {
        const m = queryMessage(to.version, to.id, seconds());
        const answer = await ask(m.cmd, m.payload, (cmd, _p, dps) => cmd === m.cmd || dps !== null);
        if (answer.dps) return answer.dps;
        if (to.version !== "3.3" || !answer.payload.includes("unvalid")) throw new TuyaError("no_answer", "the device did not tell its state");
        named = true;
      }
      const m = namedQueryMessage(to.id, seconds());
      return (await ask(m.cmd, m.payload, (_cmd, _p, dps) => dps !== null)).dps!;
    },
    async set(dps) {
      const m = controlMessage(to.version, to.id, dps, seconds());
      const { code } = await ask(m.cmd, m.payload, (cmd, _p, got) => cmd === m.cmd || (got !== null && Object.entries(dps).every(([k, v]) => got[k] === v)));
      if (code !== 0) throw new TuyaError("no_answer", `the device refused the command (${code})`);
    },
    close() {
      ready = false;
      end(new TuyaError("unreachable", "closed"));
    },
  };
}
