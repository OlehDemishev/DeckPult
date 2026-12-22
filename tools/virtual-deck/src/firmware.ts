// The deck's side of a firmware update (docs/FIRMWARE-UPDATE.md), with the same checks as firmware/src/update/fw_update.c.
// Browser-safe: WebCrypto only. Nothing is flashed; the virtual deck only takes over the new version number.
import { FirmwareProblem } from "./gen/deckpult_pb.js";

export const HEADER_BYTES = 192;
const SIGNED_BYTES = 128;
const CHUNK_BYTES = 4096;
/** As on the S3 boards. */
const SLOT_BYTES = 0x640000;

/** The three numbers of "1.2.3" or "1.2.3-anything"; undefined if it is not one. */
function numbers(version: string): number[] | undefined {
  const match = /^(\d{1,5})\.(\d{1,5})\.(\d{1,5})(-.*)?$/.exec(version);
  return match ? match.slice(1, 4).map(Number) : undefined;
}

function isOlder(a: number[], b: number[]): boolean {
  const i = a.findIndex((n, k) => n !== b[k]);
  return i >= 0 && a[i]! < b[i]!;
}

export class FirmwareReceiver {
  written = 0;
  /** Of the update being received, "" = none. */
  version = "";
  private image = new Uint8Array(0);
  private sha256 = new Uint8Array(0);

  /** `key`: the public key (65 bytes, uncompressed) whose updates are accepted. */
  constructor(private readonly key: Uint8Array) {}

  stop(): void {
    this.version = "";
    this.written = 0;
  }

  async begin(header: Uint8Array, boardId: string, running: string): Promise<FirmwareProblem> {
    this.stop();
    const text = (from: number, size: number) => new TextDecoder().decode(header.slice(from, from + size)).replace(/\0+$/, "");
    if (header.length !== HEADER_BYTES || text(0, 4) !== "DPFW") return FirmwareProblem.BAD_HEADER;
    const algorithm = { name: "ECDSA", namedCurve: "P-256" };
    const key = await crypto.subtle.importKey("raw", this.key.slice(), algorithm, false, ["verify"]);
    const signed = await crypto.subtle.verify(
      { name: "ECDSA", hash: "SHA-256" }, key, header.slice(SIGNED_BYTES), header.slice(0, SIGNED_BYTES));
    if (!signed) return FirmwareProblem.BAD_SIGNATURE;
    const view = new DataView(header.slice().buffer);
    const version = text(60, 24);
    const [next, now] = [numbers(version), numbers(running)];
    if (view.getUint32(4, true) !== 1 || !next || !now) return FirmwareProblem.BAD_HEADER;
    if (text(12, 48) !== boardId) return FirmwareProblem.WRONG_BOARD;
    if (isOlder(next, now)) return FirmwareProblem.OLDER;
    const size = view.getUint32(8, true);
    if (size === 0) return FirmwareProblem.BAD_HEADER;
    if (size > SLOT_BYTES) return FirmwareProblem.TOO_LARGE;
    this.image = new Uint8Array(size);
    this.sha256 = header.slice(84, 116);
    this.version = version;
    return FirmwareProblem.UNSPECIFIED;
  }

  chunk(offset: number, data: Uint8Array): FirmwareProblem {
    if (!this.version || offset !== this.written || data.length === 0 || data.length > CHUNK_BYTES || offset + data.length > this.image.length) {
      return FirmwareProblem.UNEXPECTED;
    }
    this.image.set(data, offset);
    this.written += data.length;
    return FirmwareProblem.UNSPECIFIED;
  }

  async finish(): Promise<FirmwareProblem> {
    if (!this.version || this.written !== this.image.length) return FirmwareProblem.UNEXPECTED;
    const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", this.image));
    return digest.every((byte, i) => byte === this.sha256[i]) ? FirmwareProblem.UNSPECIFIED : FirmwareProblem.BAD_IMAGE;
  }
}
