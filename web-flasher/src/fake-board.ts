// A board for the tests: the side of Espressif's serial protocol that esptool-js talks to, with a flash memory that
// really is erased and written. https://docs.espressif.com/projects/esptool/en/latest/esp32s3/advanced-topics/serial-protocol.html
import { createHash } from "node:crypto";
import { inflateSync } from "node:zlib";

const END = 0xc0;
const ESC = 0xdb;
const FLASH_ID_REGISTER = 0x60002058; // SPI_W0 of the ESP32-S3 and the ESP32-C3

export interface FakeOptions {
  /** Chip id as in GET_SECURITY_INFO: 9 is an ESP32-S3, 5 an ESP32-C3. */
  chip?: number;
  flashMB?: 4 | 8 | 16;
  /** Does not answer at all. */
  silent?: boolean;
  /** Another program holds the port. */
  busy?: boolean;
  /** The cable comes off after this many blocks. */
  unplugAfter?: number;
  /** One byte of the memory does not take what is written. */
  badFlash?: boolean;
}

export class FakeBoard {
  /** What happened to the memory, in order. */
  readonly events: string[] = [];
  readonly flash = new Uint8Array(64 * 1024).fill(0x11); // the maker's program
  opened = false;
  readable: ReadableStream<Uint8Array> | null = null;
  writable: WritableStream<Uint8Array> | null = null;
  private out: ReadableStreamDefaultController<Uint8Array> | undefined;
  private packet: number[] | undefined;
  private escaped = false;
  private blocks: Uint8Array[] = [];

  constructor(private readonly options: FakeOptions = {}) {}

  get port(): SerialPort {
    return this as unknown as SerialPort;
  }

  getInfo = () => ({ usbVendorId: 0x303a, usbProductId: 0x1001 });
  setSignals = async () => {};
  getSignals = async () => ({});
  addEventListener() {}
  removeEventListener() {}

  async open() {
    if (this.options.busy) throw new DOMException("Failed to open serial port.", "NetworkError");
    this.opened = true;
    this.readable = new ReadableStream({ start: (controller) => void (this.out = controller) });
    this.writable = new WritableStream({ write: (bytes) => this.receive(bytes) });
  }

  async close() {
    this.opened = false;
    this.readable = this.writable = null;
  }

  private receive(bytes: Uint8Array) {
    for (const byte of bytes) {
      if (byte === END) {
        if (this.packet?.length) {
          this.command(Uint8Array.from(this.packet));
          this.packet = undefined;
        } else this.packet = [];
      } else if (byte === ESC) this.escaped = true;
      else {
        this.packet?.push(this.escaped ? (byte === 0xdc ? END : ESC) : byte);
        this.escaped = false;
      }
    }
  }

  private send(bytes: Uint8Array) {
    const escaped = [...bytes].flatMap((byte) => (byte === END ? [ESC, 0xdc] : byte === ESC ? [ESC, 0xdd] : [byte]));
    this.out?.enqueue(Uint8Array.from([END, ...escaped, END]));
  }

  private answer(op: number, value = 0, data: ArrayLike<number> = []) {
    const packet = new Uint8Array(8 + data.length + 2);
    packet.set([1, op, data.length + 2]);
    new DataView(packet.buffer).setUint32(4, value, true);
    packet.set(data, 8);
    this.send(packet);
  }

  private command(packet: Uint8Array) {
    if (this.options.silent) return;
    const op = packet[1]!;
    const data = packet.slice(8);
    const word = (at: number) => new DataView(data.buffer).getUint32(at, true);
    switch (op) {
      case 0x08: // SYNC: eight answers, not 0 from the chip's own loader
        for (let i = 0; i < 8; i++) this.answer(op, 0x20120707);
        break;
      case 0x14: { // GET_SECURITY_INFO
        const info = new Uint8Array(20);
        info[12] = this.options.chip ?? 9;
        this.answer(op, 0, info);
        break;
      }
      case 0x0a: { // READ_REG
        const size = { 4: 0x16, 8: 0x17, 16: 0x18 }[this.options.flashMB ?? 16];
        this.answer(op, word(0) === FLASH_ID_REGISTER ? (size << 16) | 0x40c8 : 0);
        break;
      }
      case 0x06: // MEM_END starts Espressif's helper program, which says hello
        this.answer(op);
        this.send(new TextEncoder().encode("OHAI"));
        break;
      case 0xd0: // ERASE_FLASH
        this.events.push("erase");
        this.flash.fill(0xff);
        this.answer(op);
        break;
      case 0x10: // FLASH_DEFL_BEGIN
        this.events.push(`write at ${word(12)}`);
        this.blocks = [];
        this.answer(op);
        break;
      case 0x11: // FLASH_DEFL_DATA
        if (this.blocks.length === this.options.unplugAfter) {
          this.out?.error(new DOMException("The device has been lost.", "NetworkError"));
          return;
        }
        this.blocks.push(data.slice(16));
        this.answer(op);
        break;
      case 0x12: // FLASH_DEFL_END
        this.program();
        this.answer(op);
        break;
      case 0x13: // SPI_FLASH_MD5
        this.program();
        this.answer(op, 0, createHash("md5").update(this.flash.subarray(word(0), word(0) + word(4))).digest());
        break;
      default:
        this.answer(op);
    }
  }

  private program() {
    if (this.blocks.length === 0) return;
    this.flash.set(inflateSync(Buffer.concat(this.blocks)));
    if (this.options.badFlash) this.flash[100]! ^= 1;
    this.blocks = [];
  }
}
