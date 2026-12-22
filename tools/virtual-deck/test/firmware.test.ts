// The virtual deck takes firmware updates with the same checks as the firmware (docs/FIRMWARE-UPDATE.md).
import { create, fromBinary, toBinary } from "@bufbuild/protobuf";
import { beforeEach, describe, expect, it, vi } from "vitest";
import { type Body, VirtualDeck } from "../src/deck.js";
import {
  type Envelope,
  EnvelopeSchema,
  FirmwareBeginSchema,
  FirmwareChunkSchema,
  FirmwareFinishSchema,
  FirmwareProblem,
  FirmwareState,
  HelloAckSchema,
  PingSchema,
  Transport,
} from "../src/gen/deckpult_pb.js";
import { loadBoard } from "../src/node/cli.js";

const BOARD = "lcdwiki-es3c35p";
const ECDSA = { name: "ECDSA", namedCurve: "P-256" };
const image = new Uint8Array(10_000).map((_, i) => i * 31);
const keys = (await crypto.subtle.generateKey(ECDSA, true, ["sign", "verify"])) as CryptoKeyPair;
const publicKey = new Uint8Array(await crypto.subtle.exportKey("raw", keys.publicKey));

async function header(options: { board?: string; version?: string; size?: number } = {}): Promise<Uint8Array> {
  const out = new Uint8Array(192);
  const text = (at: number, value: string) => out.set(new TextEncoder().encode(value), at);
  const view = new DataView(out.buffer);
  text(0, "DPFW");
  view.setUint32(4, 1, true);
  view.setUint32(8, options.size ?? image.length, true);
  text(12, options.board ?? BOARD);
  text(60, options.version ?? "0.1.0");
  out.set(new Uint8Array(await crypto.subtle.digest("SHA-256", image)), 84);
  out.set(new Uint8Array(await crypto.subtle.sign({ name: "ECDSA", hash: "SHA-256" }, keys.privateKey, out.slice(0, 128))), 128);
  return out;
}

let deck: VirtualDeck;
let answers: Envelope["body"][];
let send: (body: Body) => Promise<{ state: FirmwareState; problem: FirmwareProblem; written: number }>;

function open(options: Partial<ConstructorParameters<typeof VirtualDeck>[0]> = {}, transport = Transport.BLE, version = 1): void {
  deck = new VirtualDeck({ board: loadBoard(BOARD), firmwareKey: publicKey, ...options });
  answers = [];
  const link = deck.openLink(transport, { send: (bytes) => answers.push(fromBinary(EnvelopeSchema, bytes).body), close: () => {} });
  let seq = 0;
  const post = (body: Body) => deck.receiveOn(link, toBinary(EnvelopeSchema, create(EnvelopeSchema, { seq: ++seq, body })));
  if (transport === Transport.USB) post({ case: "ping", value: create(PingSchema) });
  else seq = 1;
  post({ case: "helloAck", value: create(HelloAckSchema, { protocolVersion: version, hostId: "h" }) });
  send = async (body) => {
    answers.length = 0;
    post(body);
    await vi.waitFor(() => expect(answers.some((a) => a.case === "firmwareStatus")).toBe(true), { interval: 2 });
    const answer = answers.find((a) => a.case === "firmwareStatus")!;
    if (answer.case !== "firmwareStatus") throw new Error();
    return answer.value;
  };
}

const begin = (h: Uint8Array) => send({ case: "firmwareBegin", value: create(FirmwareBeginSchema, { header: h }) });
const chunk = (offset: number, data: Uint8Array) => send({ case: "firmwareChunk", value: create(FirmwareChunkSchema, { offset, data }) });
const finish = () => send({ case: "firmwareFinish", value: create(FirmwareFinishSchema) });
async function transfer(data = image) {
  for (let at = 0; at < data.length; at += 4096) await chunk(at, data.slice(at, at + 4096));
  return finish();
}

describe("firmware update", () => {
  beforeEach(() => open({}, Transport.USB));

  it("takes a signed update, also on a protocol mismatch, and restarts with its version", async () => {
    for (const protocol of [1, 99]) {
      open({}, Transport.USB, protocol);
      expect((await begin(await header())).state).toBe(FirmwareState.RECEIVING);
      expect(await transfer()).toMatchObject({ state: FirmwareState.RESTARTING, written: image.length });
      expect(deck.firmwareVersion).toBe("0.1.0");
      expect(deck.links[0]!.started).toBe(false);
    }
  });

  it("goes back to the old version when told to", async () => {
    open({ firmwareGoesBack: true }, Transport.USB);
    await begin(await header());
    expect((await transfer()).state).toBe(FirmwareState.RESTARTING);
    expect(deck.firmwareVersion).toBe("0.0.0-virtual");
  });

  it("refuses headers like the firmware does", async () => {
    const changed = await header();
    changed[60]! ^= 1;
    const cases: [Uint8Array, FirmwareProblem][] = [
      [changed, FirmwareProblem.BAD_SIGNATURE],
      [(await header()).slice(1), FirmwareProblem.BAD_HEADER],
      [await header({ board: "other" }), FirmwareProblem.WRONG_BOARD],
      [await header({ version: "x" }), FirmwareProblem.BAD_HEADER],
      [await header({ size: 0 }), FirmwareProblem.BAD_HEADER],
      [await header({ size: 0x640001 }), FirmwareProblem.TOO_LARGE],
    ];
    for (const [h, problem] of cases) expect(await begin(h)).toMatchObject({ state: FirmwareState.REFUSED, problem });
    open({ firmwareVersion: "0.2.0" }, Transport.USB);
    expect((await begin(await header())).problem).toBe(FirmwareProblem.OLDER);
  });

  it("refuses a wrong order, a damaged image and other links", async () => {
    expect((await chunk(0, image.slice(0, 10))).problem).toBe(FirmwareProblem.UNEXPECTED);
    await begin(await header());
    expect((await chunk(5, image.slice(0, 10))).problem).toBe(FirmwareProblem.UNEXPECTED);
    expect((await chunk(0, image.slice(0, 10))).problem).toBe(FirmwareProblem.UNEXPECTED); // over: start again
    await begin(await header());
    expect((await transfer(image.map((b, i) => (i === 9000 ? b ^ 1 : b)))).problem).toBe(FirmwareProblem.BAD_IMAGE);
    open({}, Transport.BLE);
    expect((await begin(await header())).problem).toBe(FirmwareProblem.UNEXPECTED);
  });
});
