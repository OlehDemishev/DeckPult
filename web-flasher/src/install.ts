// Puts DeckPult on a new board from the browser (D-044, D-075): Espressif's esptool-js over Web Serial. The same steps
// and refusals as in the Mac app: look at the board first, and erase it only if it can be the chosen one.
import { ESPLoader, Transport } from "esptool-js";
import type { Board } from "./boards";

export type Problem = "no_answer" | "port_busy" | "wrong_chip" | "small_flash" | "no_image" | "interrupted";

export type State =
  | { step: "idle" }
  | { step: "loading" | "checking" | "erasing" }
  | { step: "writing"; percent: number }
  | { step: "done" }
  | { step: "failed"; problem: Problem };

/** USB vendors to offer: Espressif (the boards' own USB) and WCH (the serial bridge at UART1 of the 7-inch board). */
export const PORT_FILTERS: SerialPortFilter[] = [{ usbVendorId: 0x303a }, { usbVendorId: 0x1a86 }];

const BAUD = 460800;

class Refusal extends Error {
  constructor(readonly problem: Problem) {
    super(problem);
  }
}

export async function install(
  board: Board,
  port: SerialPort,
  loadImage: (board: Board) => Promise<Uint8Array>,
  onState: (state: State) => void,
  log: (line: string) => void = (line) => console.info(line),
): Promise<void> {
  const transport = new Transport(port);
  const terminal = { clean: () => {}, writeLine: log, write: log };
  // Before the first byte is erased nothing on the board has changed; afterwards it needs a complete installation.
  let problem: Problem = "no_image";
  try {
    onState({ step: "loading" });
    const image = await loadImage(board);

    problem = "no_answer";
    onState({ step: "checking" });
    const loader = new ESPLoader({ transport, baudrate: BAUD, romBaudrate: 115200, terminal });
    await loader.main();
    const chip = loader.chip.CHIP_NAME.toLowerCase().replaceAll("-", "");
    const size = await loader.detectFlashSize();
    const refusal = chip !== board.chip ? "wrong_chip" : flashMB(size) < board.flash_mb ? "small_flash" : undefined;
    if (refusal) {
      await loader.after("hard_reset").catch(() => {}); // back to its own program
      throw new Refusal(refusal);
    }

    problem = "interrupted";
    onState({ step: "erasing" });
    await loader.eraseFlash();
    onState({ step: "writing", percent: 0 });
    // Compares the board's memory with the image at the end and throws if they differ. "keep": the image is complete;
    // changing its header would break its checksum.
    await loader.writeFlash({
      fileArray: [{ data: image, address: 0 }],
      flashMode: "keep",
      flashFreq: "keep",
      flashSize: "keep",
      eraseAll: false,
      compress: true,
      reportProgress: (_file, written, total) =>
        onState({ step: "writing", percent: Math.floor((100 * written) / total) }),
    });
    // The board may drop off USB while it restarts. DeckPult is on it by now.
    await loader.after("hard_reset").catch((error: unknown) => log(`restart: ${String(error)}`));
    onState({ step: "done" });
  } catch (error) {
    log(String(error));
    if (error instanceof Refusal) problem = error.problem;
    // Web Serial's word for a port that another program holds.
    else if (problem === "no_answer" && error instanceof DOMException && error.name === "NetworkError") problem = "port_busy";
    onState({ step: "failed", problem });
  } finally {
    await transport.disconnect().catch(() => {});
  }
}

function flashMB(size: string | undefined): number {
  const match = size?.match(/^(\d+)MB$/);
  return match ? Number(match[1]) : 0;
}
