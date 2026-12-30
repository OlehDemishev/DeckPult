// Board profile (boards/<id>.json) -> Hello. Pure code: the caller reads the file (Node) or fetches it (browser).
import { create } from "@bufbuild/protobuf";
import {
  type Hello,
  HelloSchema,
  ProtocolVersion,
  ScreenShape,
  Transport,
} from "./gen/deckpult_pb.js";
import { isDeviceId } from "./link/wifi.js";

export const FIRMWARE_VERSION = "0.0.0-virtual";

/** The parts of a board profile the virtual deck needs. Unknown values in profiles are the string "TODO". */
export interface BoardProfile {
  id: string;
  display: { width: number; height: number; shape?: string };
  touch?: { points?: unknown };
  memory?: { psram_mb?: unknown };
  capabilities?: { usb_hid?: boolean; ble?: boolean; wifi?: boolean };
}

export function parseBoardProfile(json: unknown): BoardProfile {
  const p = json as BoardProfile;
  if (typeof p?.id !== "string" || typeof p.display?.width !== "number" || typeof p.display?.height !== "number") {
    throw new Error("board profile needs id, display.width and display.height");
  }
  return p;
}

export interface HelloOptions {
  slot?: number; // host slot 0..2
  /** "dp-" + 12 lowercase hex digits (docs/LINK.md); default: virtualDeviceId(board, slot). */
  deviceId?: string;
  transport?: Transport;
  /** Default: FIRMWARE_VERSION. */
  firmwareVersion?: string;
  /** Default true: the deck shows the host's questions (D-071). */
  questions?: boolean;
  /** The deck takes firmware updates. */
  firmwareUpdate?: boolean;
}

/**
 * A stable made-up device id for a virtual deck: "dp-02" + 10 hex digits from the board id and slot. 02 marks a locally
 * administered MAC, so it never equals a real chip's.
 */
export function virtualDeviceId(boardId: string, slot: number): string {
  const fnv = (text: string, seed: number) => {
    let h = seed >>> 0;
    for (const c of new TextEncoder().encode(text)) h = Math.imul(h ^ c, 0x01000193) >>> 0;
    return h;
  };
  const a = fnv(`${boardId}/${slot}`, 0x811c9dc5);
  const b = fnv(`${slot}/${boardId}`, 0x01000193);
  return `dp-02${a.toString(16).padStart(8, "0")}${(b & 0xff).toString(16).padStart(2, "0")}`;
}

export function helloFromBoard(board: BoardProfile, options: HelloOptions = {}): Hello {
  const slot = options.slot ?? 0;
  if (!Number.isInteger(slot) || slot < 0 || slot > 2) throw new Error(`host slot must be 0, 1 or 2, got ${slot}`);
  const deviceId = options.deviceId ?? virtualDeviceId(board.id, slot);
  if (!isDeviceId(deviceId)) throw new Error(`device id must be "dp-" and 12 lowercase hex digits, got "${deviceId}"`);
  const caps = board.capabilities ?? {};
  const points = board.touch?.points;
  const psram = board.memory?.psram_mb;
  return create(HelloSchema, {
    protocolVersion: ProtocolVersion.CURRENT,
    firmwareVersion: options.firmwareVersion ?? FIRMWARE_VERSION,
    deviceId,
    boardId: board.id,
    width: board.display.width,
    height: board.display.height,
    shape:
      board.display.shape === "round"
        ? ScreenShape.ROUND
        : board.display.shape === "rect"
          ? ScreenShape.RECT
          : ScreenShape.UNSPECIFIED,
    capabilities: {
      usbHid: caps.usb_hid === true,
      ble: caps.ble === true,
      wifi: caps.wifi === true,
      touchPoints: typeof points === "number" ? points : 0,
      psram: typeof psram === "number" && psram > 0,
      firmwareUpdate: options.firmwareUpdate === true,
      questions: options.questions !== false,
    },
    transport: options.transport ?? Transport.WIFI,
    hostSlot: slot,
  });
}
