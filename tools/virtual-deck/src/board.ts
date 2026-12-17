// Board profile (boards/<id>.json) -> Hello. Pure code: the caller reads the file (Node) or fetches it (browser).
import { create } from "@bufbuild/protobuf";
import {
  type Hello,
  HelloSchema,
  ProtocolVersion,
  ScreenShape,
  Transport,
} from "./gen/deckpult_pb.js";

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
  deviceId?: string;
  transport?: Transport;
}

export function helloFromBoard(board: BoardProfile, options: HelloOptions = {}): Hello {
  const slot = options.slot ?? 0;
  if (!Number.isInteger(slot) || slot < 0 || slot > 2) throw new Error(`host slot must be 0, 1 or 2, got ${slot}`);
  const caps = board.capabilities ?? {};
  const points = board.touch?.points;
  const psram = board.memory?.psram_mb;
  return create(HelloSchema, {
    protocolVersion: ProtocolVersion.CURRENT,
    firmwareVersion: FIRMWARE_VERSION,
    deviceId: options.deviceId ?? `vd-${board.id}-${slot}`,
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
    },
    transport: options.transport ?? Transport.WIFI,
    hostSlot: slot,
  });
}
