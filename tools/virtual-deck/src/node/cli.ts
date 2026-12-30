// Command-line entry points (Node only). See README for usage.
import { fromJson, type JsonValue } from "@bufbuild/protobuf";
import { existsSync, readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { parseArgs } from "node:util";
import { fileURLToPath } from "node:url";
import { parseBoardProfile, type BoardProfile } from "../board.js";
import { VirtualDeck, type Layout } from "../deck.js";
import { type Envelope, PageSchema, PageTransition, Transport } from "../gen/deckpult_pb.js";
import { fromHex } from "../link/bytes.js";
import { LINK_TIMING } from "../link/timing.js";
import { checkWifiOptions } from "../link/wifi-client.js";
import { isDeviceId, LINK_KEY_BYTES } from "../link/wifi.js";
import { envelopeForLog } from "../redact.js";
import { parseScript, runScript, sleep } from "../script.js";
import { MockHost, type MockHostOptions } from "./mock-host.js";
import { createPty, type SerialStream } from "./serial.js";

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

/** Layout file: {"layoutId", "revision", "startPageId", "rotation", "wallpaper", "transition", "pages": [Page in protobuf JSON]}. */
export function loadLayout(path: string): Layout {
  const json = JSON.parse(readFileSync(path, "utf8")) as Record<string, unknown>;
  if (!Array.isArray(json.pages)) throw new Error(`${path}: "pages" must be an array`);
  return {
    layoutId: String(json.layoutId ?? ""),
    revision: Number(json.revision ?? 1),
    startPageId: String(json.startPageId ?? ""),
    rotation: Number(json.rotation ?? 0),
    wallpaper: typeof json.wallpaper === "string" ? json.wallpaper : "",
    transition: parseTransition(json.transition),
    pages: json.pages.map((page: JsonValue) => fromJson(PageSchema, page)),
  };
}

function parseTransition(value: unknown): PageTransition {
  if (typeof value === "number" && value >= 0 && value <= PageTransition.NONE) return value as PageTransition;
  switch (value) {
    case "PAGE_TRANSITION_SLIDE":
      return PageTransition.SLIDE;
    case "PAGE_TRANSITION_FADE":
      return PageTransition.FADE;
    case "PAGE_TRANSITION_ZOOM":
      return PageTransition.ZOOM;
    case "PAGE_TRANSITION_NONE":
      return PageTransition.NONE;
    default:
      return PageTransition.UNSPECIFIED;
  }
}

/**
 * A link key file: 64 hex digits (whitespace around them is ignored). The key itself never appears in an error
 * message or a log line.
 */
export function loadKeyFile(path: string): Uint8Array {
  let key: Uint8Array;
  try {
    key = fromHex(readFileSync(path, "utf8").trim());
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code) throw new Error(`cannot read key file ${path}`);
    throw new Error(`key file ${path} must hold ${LINK_KEY_BYTES * 2} hex digits`);
  }
  if (key.length !== LINK_KEY_BYTES) throw new Error(`key file ${path} must hold ${LINK_KEY_BYTES * 2} hex digits`);
  return key;
}

const transportName = (t: Transport) => (t === Transport.USB ? "usb" : t === Transport.BLE ? "ble" : "wifi");
const logEnvelope = (print: (line: string) => void) => (direction: "in" | "out", envelope: Envelope, transport: Transport) =>
  print(`${transportName(transport)} ${direction === "in" ? "<-" : "->"} ${envelopeForLog(envelope)}`);

const DECK_USAGE = `usage: deck --board <board-id> (--url ws://host:port/deck --key-file <file> | --url ws://127.0.0.1:port/deck --insecure | --pty)
            [--script file.json] [--slot 0..2] [--device-id dp-xxxxxxxxxxxx] [--boards-dir dir]
            [--firmware-key <public key, 130 hex digits> [--firmware-goes-back]]`;

/** Thrown by deckMain's argument checks: exit code 2. */
class UsageError extends Error {}

/** `deck …` (see DECK_USAGE). Returns the exit code; without --script it runs until interrupted. */
export async function deckMain(argv: string[], print: (line: string) => void = console.log): Promise<number> {
  let deck: VirtualDeck;
  let values: Record<string, string | boolean | undefined>;
  try {
    ({ values } = parseArgs({
      args: argv,
      options: {
        url: { type: "string" },
        "key-file": { type: "string" },
        insecure: { type: "boolean", default: false },
        pty: { type: "boolean", default: false },
        board: { type: "string" },
        script: { type: "string" },
        slot: { type: "string", default: "0" },
        "device-id": { type: "string" },
        "boards-dir": { type: "string" },
        "firmware-key": { type: "string" },
        "firmware-goes-back": { type: "boolean", default: false },
      },
    }));
    const url = values.url as string | undefined;
    if (!values.board || (!url && !values.pty)) throw new UsageError("--board and --url or --pty are required");
    if (!url && (values["key-file"] || values.insecure)) throw new UsageError("--key-file and --insecure need --url");
    const linkKey = values["key-file"] ? loadKeyFile(values["key-file"] as string) : undefined;
    if (url) {
      try {
        checkWifiOptions(url, { linkKey, insecure: values.insecure as boolean });
      } catch (error) {
        throw new UsageError((error as Error).message.replace("link key", "link key (--key-file)").replace("insecure test mode", "--insecure test mode"));
      }
    }
    const deviceId = values["device-id"] as string | undefined;
    if (deviceId !== undefined && !isDeviceId(deviceId)) throw new UsageError(`--device-id must be "dp-" and 12 lowercase hex digits`);
    const firmwareKey = values["firmware-key"] ? fromHex(values["firmware-key"] as string) : undefined;
    if (firmwareKey && firmwareKey.length !== 65) throw new UsageError("--firmware-key must have 130 hex digits");
    deck = new VirtualDeck({
      firmwareKey,
      firmwareGoesBack: values["firmware-goes-back"] as boolean,
      board: loadBoard(values.board as string, values["boards-dir"] as string | undefined),
      slot: Number(values.slot),
      deviceId,
      linkKey,
      insecure: values.insecure as boolean,
      autoWifi: true,
      onEnvelope: logEnvelope(print),
      onLog: (line) => print(`# ${line}`),
    });
  } catch (error) {
    print(`error: ${(error as Error).message}`);
    print(DECK_USAGE);
    return 2;
  }
  const steps = values.script ? parseScript(JSON.parse(readFileSync(values.script as string, "utf8"))) : undefined;
  const url = values.url as string | undefined;

  let pty: SerialStream | undefined;
  if (values.pty) {
    try {
      pty = await createPty();
    } catch (error) {
      print(`error: cannot create a pseudo terminal: ${(error as Error).message}`);
      return 1;
    }
    const usb = deck.attachUsb((bytes) => pty!.write(bytes));
    pty.onData((bytes) => usb.push(bytes));
    pty.onClose((reason) => {
      print(`# pty closed: ${reason}`);
      usb.detach();
    });
    print(`pty: ${pty.path}`);
    deck.log(`virtual DeckPult ${deck.deviceId} booted`); // like a board's boot log, before any frame
  }
  const shutdown = async () => {
    await deck.close();
    await pty?.close();
  };

  if (steps) {
    try {
      if (url) await deck.connect(url);
      while (!deck.connected) await sleep(20); // --pty: until the app has opened the session
    } catch (error) {
      print(`error: ${(error as Error).message}`);
      await shutdown();
      return 1;
    }
    const result = await runScript(deck, steps, print);
    await shutdown();
    print(result.ok ? `script passed (${steps.length} steps)` : `script failed at step ${result.failedStep}: ${result.message}`);
    return result.ok ? 0 : 1;
  }

  if (pty) print(`waiting for an app on ${pty.path}; press Ctrl-C to quit`);
  if (url) void keepConnected(deck, url, print);
  return new Promise<number>(() => {}); // runs until interrupted
}

/** Interactive Wi-Fi: reconnect with back-off (1 s doubling to 30 s), like a board. */
async function keepConnected(deck: VirtualDeck, url: string, print: (line: string) => void): Promise<void> {
  let delay = 0;
  for (;;) {
    try {
      await deck.connect(url);
      print("connected; press Ctrl-C to quit");
      delay = 0;
      while (deck.links.some((l) => l.transport === Transport.WIFI)) await sleep(100);
      print("# wifi link lost");
    } catch (error) {
      print(`# ${(error as Error).message}`);
    }
    delay = Math.min(LINK_TIMING.wifiRetryMaxMs, delay === 0 ? LINK_TIMING.wifiRetryMinMs : delay * 2);
    print(`# retry in ${delay} ms`);
    await sleep(delay);
  }
}

const HOST_USAGE = `usage: mock-host [--port 8765] [--listen 127.0.0.1] [--layout file.json]
                 [--key-file <file> --device-id dp-xxxxxxxxxxxx | --insecure]
                 [--serial <path> [--provision <ssid>]]`;

/** `mock-host …` (see HOST_USAGE). Resolves with the running host, or with an exit code (2 bad arguments, 1 failure). */
export async function mockHostMain(argv: string[], print: (line: string) => void = console.log): Promise<MockHost | number> {
  let options: MockHostOptions;
  let values: Record<string, string | boolean | undefined>;
  try {
    ({ values } = parseArgs({
      args: argv,
      options: {
        port: { type: "string", default: "8765" },
        listen: { type: "string", default: "127.0.0.1" },
        layout: { type: "string" },
        "key-file": { type: "string" },
        "device-id": { type: "string" },
        insecure: { type: "boolean", default: false },
        serial: { type: "string" },
        provision: { type: "string" },
      },
    }));
    if (Boolean(values["key-file"]) !== Boolean(values["device-id"])) throw new Error("--key-file and --device-id go together");
    if (values["device-id"] && !isDeviceId(values["device-id"] as string)) throw new Error(`--device-id must be "dp-" and 12 lowercase hex digits`);
    if (values.provision && !values.serial) throw new Error("--provision needs --serial");
    if (values.provision && values.insecure) throw new Error("--provision hands out link keys; it does not go with --insecure");
    const keys = new Map<string, Uint8Array>();
    if (values["key-file"]) keys.set(values["device-id"] as string, loadKeyFile(values["key-file"] as string));
    options = {
      port: Number(values.port),
      listen: values.listen as string,
      layout: values.layout ? loadLayout(values.layout as string) : undefined,
      keys,
      insecure: values.insecure as boolean,
      provision: values.provision ? { ssid: values.provision as string } : undefined,
      onEnvelope: logEnvelope(print),
      onLog: (line: string) => print(`# ${line}`),
    };
  } catch (error) {
    print(`error: ${(error as Error).message}`);
    print(HOST_USAGE);
    return 2;
  }
  let host: MockHost;
  try {
    host = await MockHost.start(options);
  } catch (error) {
    print(`error: ${(error as Error).message}`);
    return 1;
  }
  print(`mock host listening on ${host.url} (${values.insecure ? "insecure test mode, no encryption" : "encrypted"}), host id ${host.hostId}`);
  if (values.serial) {
    try {
      await host.openSerial(values.serial as string);
    } catch (error) {
      print(`error: cannot open ${values.serial}: ${(error as Error).message}`);
    }
  }
  return host;
}
