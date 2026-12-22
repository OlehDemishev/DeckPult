// A simulated Tuya lamp: the device's side of the local protocol, on a real TCP port of this computer.
import { createCipheriv, createHmac, randomBytes } from "node:crypto";
import { createServer, type Server, type Socket } from "node:net";
import { CMD, crc32, decodeFrame, ecbEncrypt, encodeGcm, FrameReader, proof, sessionKey, type Dps, type TuyaVersion } from "../../plugins/smart-home/tuya-protocol.js";

interface Client {
  key: Buffer;
  socket: Socket;
  /** Messages go out one after another, each in two pieces: TCP does not keep messages together. */
  send(bytes: Buffer): void;
}

function sender(socket: Socket): Client["send"] {
  const pieces: Buffer[] = [];
  let busy = false;
  const next = () => {
    const piece = pieces.shift();
    busy = piece !== undefined && !socket.destroyed;
    if (!busy) return;
    socket.write(piece!);
    setImmediate(next);
  };
  return (bytes) => {
    pieces.push(bytes.subarray(0, 9), bytes.subarray(9));
    if (!busy) next();
  };
}

/** As a device answers: with a return code in front, which commands from an app do not have. */
export function deviceFrame(version: TuyaVersion, key: Buffer, seq: number, cmd: number, payload: string | Buffer, versionHeader = false): Buffer {
  const code = Buffer.alloc(4);
  const plain = Buffer.from(payload as string);
  const header = versionHeader ? Buffer.concat([Buffer.from(version), Buffer.alloc(12)]) : Buffer.alloc(0);
  if (version === "3.5") return encodeGcm(key, seq, cmd, Buffer.concat([code, header, plain]));
  const sealed = version === "3.4" ? ecbEncrypt(Buffer.concat([header, plain]), key) : Buffer.concat([header, plain.length ? ecbEncrypt(plain, key) : plain]);
  const body = Buffer.concat([code, sealed]);
  const head = Buffer.alloc(16);
  head.writeUInt32BE(0x55aa, 0);
  head.writeUInt32BE(seq, 4);
  head.writeUInt32BE(cmd, 8);
  head.writeUInt32BE(body.length + (version === "3.4" ? 36 : 8), 12);
  const signed = Buffer.concat([head, body]);
  const sum = Buffer.alloc(4);
  sum.writeUInt32BE(crc32(signed));
  return Buffer.concat([signed, version === "3.4" ? createHmac("sha256", key).update(signed).digest() : sum, Buffer.from("0000aa55", "hex")]);
}

export class SimulatedLamp {
  readonly sets: Dps[] = [];
  connections = 0;
  heartbeats = 0;
  /** Swallows commands, as a lamp that lost its power does. */
  silent = false;
  /** Refuses the normal query of 3.3, as some devices do. */
  picky = false;
  private readonly clients = new Set<Client>();
  private server!: Server;
  private readonly localKey: Buffer;

  constructor(readonly version: TuyaVersion, localKey: string, readonly dps: Dps) {
    this.localKey = Buffer.from(localKey);
  }

  async start(port = 0): Promise<number> {
    this.server = createServer((socket) => this.serve(socket));
    await new Promise<void>((r) => this.server.listen(port, "127.0.0.1", r));
    return (this.server.address() as { port: number }).port;
  }

  async stop(): Promise<void> {
    for (const c of this.clients) c.socket.destroy();
    await new Promise((r) => this.server.close(r));
  }

  /** Changed by the phone app: everyone connected hears of it. */
  change(dps: Dps): void {
    Object.assign(this.dps, dps);
    const text = this.version === "3.3" ? { dps } : { protocol: 4, t: 1, data: { dps } };
    for (const c of this.clients) c.send(deviceFrame(this.version, c.key, 0, CMD.status, JSON.stringify(text), true));
  }

  private serve(socket: Socket): void {
    this.connections++;
    const client: Client = { key: this.localKey, socket, send: sender(socket) };
    this.clients.add(client);
    const reader = new FrameReader();
    let appNonce = Buffer.alloc(0);
    const ownNonce = randomBytes(16);
    socket.on("error", () => undefined);
    socket.on("close", () => this.clients.delete(client));
    socket.on("data", (chunk) => {
      for (const frame of reader.push(chunk)) {
        if (this.silent) continue;
        let payload: Buffer;
        try {
          ({ payload } = decodeFrame(this.version, client.key, frame));
        } catch {
          socket.destroy(); // Wrong key.
          return;
        }
        const answer = (cmd: number, data: string | Buffer) => client.send(deviceFrame(this.version, client.key, frame.seq, cmd, data));
        if (frame.cmd === CMD.sessionStart) {
          appNonce = Buffer.from(payload);
          answer(CMD.sessionResponse, Buffer.concat([ownNonce, proof(this.localKey, appNonce)]));
        } else if (frame.cmd === CMD.sessionFinish) {
          if (!payload.equals(proof(this.localKey, ownNonce))) return void socket.destroy();
          client.key = sessionKey(this.version as "3.4" | "3.5", this.localKey, appNonce, ownNonce);
        } else if (frame.cmd === CMD.heartbeat) {
          this.heartbeats++;
          answer(CMD.heartbeat, "");
        } else if (frame.cmd === CMD.query && this.picky) answer(frame.cmd, "json obj data unvalid");
        else if (frame.cmd === CMD.query || frame.cmd === CMD.queryNew) answer(frame.cmd, JSON.stringify({ dps: this.dps }));
        else this.control(client, JSON.parse(payload.toString()) as { dps?: Dps; data?: { dps: Dps } }, () => answer(frame.cmd, ""));
      }
    });
  }

  private control(client: Client, message: { dps?: Dps; data?: { dps: Dps } }, acknowledge: () => void): void {
    const dps = message.dps ?? message.data!.dps;
    if (Object.values(dps).every((v) => v === null)) {
      client.send(deviceFrame(this.version, client.key, 0, CMD.status, JSON.stringify({ dps: this.dps }), true));
      return;
    }
    this.sets.push(dps);
    Object.assign(this.dps, dps);
    acknowledge();
    // Reports a little later, what is true by then.
    setImmediate(() => setImmediate(() => this.change(Object.fromEntries(Object.keys(dps).map((k) => [k, this.dps[k]])))));
  }
}

/** What a device sends to everyone on the network. */
export function announcement(version: TuyaVersion, id: string, ip: string, udpKey: Buffer): Buffer {
  const text = JSON.stringify({ ip, gwId: id, active: 2, encrypt: true, productKey: "key", version });
  if (version === "3.5") return encodeGcm(udpKey, 0, 0x13, Buffer.concat([Buffer.alloc(4), Buffer.from(text)]));
  const c = createCipheriv("aes-128-ecb", udpKey, null);
  const body = Buffer.concat([Buffer.alloc(4), c.update(text), c.final()]);
  const head = Buffer.alloc(16);
  head.writeUInt32BE(0x55aa, 0);
  head.writeUInt32BE(0x13, 8);
  head.writeUInt32BE(body.length + 8, 12);
  const signed = Buffer.concat([head, body]);
  const tail = Buffer.alloc(8);
  tail.writeUInt32BE(crc32(signed), 0);
  tail.writeUInt32BE(0xaa55, 4);
  return Buffer.concat([signed, tail]);
}
