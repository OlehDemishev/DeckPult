// Command-line entry points (Node only). See README for usage.
import { fromJson, toJson, type JsonValue } from "@bufbuild/protobuf";
import { existsSync, readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { parseArgs } from "node:util";
import { fileURLToPath } from "node:url";
import { parseBoardProfile, type BoardProfile } from "../board.js";
import { VirtualDeck, type Layout } from "../deck.js";
import { type Envelope, EnvelopeSchema, PageSchema } from "../gen/deckpult_pb.js";
import { parseScript, runScript } from "../script.js";
import { MockHost } from "./mock-host.js";

/** The repository's boards/ folder, found by walking up from this file (works from src/ and from dist/). */
export function findBoardsDir(): string {
  for (let dir = dirname(fileURLToPath(import.meta.url)); dir !== dirname(dir); dir = dirname(dir)) {
    if (existsSync(join(dir, "boards")) && existsSync(join(dir, "proto"))) return join(dir, "boards");
  }
  throw new Error("cannot find the boards/ folder; pass --boards-dir");
}

export function loadBoard(id: string, dir = findBoardsDir()): BoardProfile {
  if (!/^[a-z0-9-]+$/.test(id)) throw new Error(`invalid board id "${id}"`);
  return parseBoardProfile(JSON.parse(readFileSync(join(dir, `${id}.json`), "utf8")));
}

/** Layout file: {"layoutId", "revision", "startPageId", "pages": [Page in protobuf JSON]}. */
export function loadLayout(path: string): Layout {
  const json = JSON.parse(readFileSync(path, "utf8")) as Record<string, unknown>;
  if (!Array.isArray(json.pages)) throw new Error(`${path}: "pages" must be an array`);
  return {
    layoutId: String(json.layoutId ?? ""),
    revision: Number(json.revision ?? 1),
    startPageId: String(json.startPageId ?? ""),
    pages: json.pages.map((page: JsonValue) => fromJson(PageSchema, page)),
  };
}

const logEnvelope = (print: (line: string) => void) => (direction: "in" | "out", envelope: Envelope) =>
  print(`${direction === "in" ? "<-" : "->"} ${JSON.stringify(toJson(EnvelopeSchema, envelope))}`);

/** `deck --url ws://… --board <id> [--script file.json] [--slot n] [--device-id id]`. Returns the exit code. */
export async function deckMain(argv: string[], print: (line: string) => void = console.log): Promise<number> {
  const { values } = parseArgs({
    args: argv,
    options: {
      url: { type: "string" },
      board: { type: "string" },
      script: { type: "string" },
      slot: { type: "string", default: "0" },
      "device-id": { type: "string" },
      "boards-dir": { type: "string" },
    },
  });
  if (!values.url || !values.board) {
    print("usage: deck --url ws://127.0.0.1:8765 --board <board-id> [--script file.json] [--slot 0..2] [--device-id id]");
    return 2;
  }
  const deck = new VirtualDeck({
    board: loadBoard(values.board, values["boards-dir"]),
    slot: Number(values.slot),
    deviceId: values["device-id"],
    onEnvelope: logEnvelope(print),
  });
  const steps = values.script ? parseScript(JSON.parse(readFileSync(values.script, "utf8"))) : undefined;
  try {
    await deck.connect(values.url);
  } catch (error) {
    print(`error: ${(error as Error).message}`);
    return 1;
  }
  if (!steps) {
    print("connected; press Ctrl-C to quit");
    return new Promise<number>(() => {}); // runs until interrupted
  }
  const result = await runScript(deck, steps, print);
  await deck.close();
  print(result.ok ? `script passed (${steps.length} steps)` : `script failed at step ${result.failedStep}: ${result.message}`);
  return result.ok ? 0 : 1;
}

/** `mock-host [--port 8765] [--layout file.json]`. Runs until interrupted. */
export async function mockHostMain(argv: string[], print: (line: string) => void = console.log): Promise<MockHost> {
  const { values } = parseArgs({
    args: argv,
    options: { port: { type: "string", default: "8765" }, layout: { type: "string" } },
  });
  const host = await MockHost.start({
    port: Number(values.port),
    layout: values.layout ? loadLayout(values.layout) : undefined,
    onEnvelope: logEnvelope(print),
  });
  print(`mock host listening on ${host.url}`);
  return host;
}
