// Serial streams for the USB link (Node only, macOS and Linux): a pseudo terminal for `deck --pty`, or an existing
// serial device for `mock-host --serial`. Both go through scripts/serial-bridge.py (Python standard library), because
// Node cannot open a pseudo terminal or set a port to raw mode without a native module.
import { spawn } from "node:child_process";
import { existsSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

export interface SerialStream {
  /** The device path (for --pty: the path an app opens). */
  readonly path: string;
  write(bytes: Uint8Array): void;
  onData(listener: (bytes: Uint8Array) => void): void;
  /** Called once when the bridge ends (the device is gone, or close()). */
  onClose(listener: (reason: string) => void): void;
  close(): Promise<void>;
}

function bridgeScript(): string {
  for (let dir = dirname(fileURLToPath(import.meta.url)); dir !== dirname(dir); dir = dirname(dir)) {
    const candidate = join(dir, "scripts", "serial-bridge.py");
    if (existsSync(candidate)) return candidate;
  }
  throw new Error("cannot find scripts/serial-bridge.py");
}

function startBridge(args: string[]): Promise<SerialStream> {
  if (process.platform === "win32") return Promise.reject(new Error("serial bridges need macOS or Linux"));
  const child = spawn("python3", ["-I", bridgeScript(), ...args], { stdio: ["pipe", "pipe", "pipe"] });
  const dataListeners: ((bytes: Uint8Array) => void)[] = [];
  const closeListeners: ((reason: string) => void)[] = [];
  let lastError = "";
  let closed = false;
  return new Promise((resolve, reject) => {
    let stderr = "";
    let path: string | undefined;
    child.stdout.on("data", (chunk: Buffer) => {
      const bytes = new Uint8Array(chunk);
      for (const listener of dataListeners) listener(bytes);
    });
    child.stdin.on("error", () => {}); // the bridge ended; reported through "exit"
    child.stderr.setEncoding("utf8");
    child.stderr.on("data", (text: string) => {
      stderr += text;
      let newline: number;
      while ((newline = stderr.indexOf("\n")) >= 0) {
        const line = stderr.slice(0, newline);
        stderr = stderr.slice(newline + 1);
        const match = /^(PTY|OPEN) (.+)$/.exec(line);
        if (match && !path) {
          path = match[2]!;
          resolve(stream(path));
        } else if (line.startsWith("ERROR ")) {
          lastError = line.slice(6);
        }
      }
    });
    child.on("error", (error) => reject(new Error(`cannot start python3: ${error.message}`)));
    child.on("exit", () => {
      closed = true;
      const reason = lastError || "serial bridge ended";
      if (!path) reject(new Error(reason));
      for (const listener of closeListeners) listener(reason);
    });

    const stream = (p: string): SerialStream => ({
      path: p,
      write: (bytes) => {
        if (!closed) child.stdin.write(bytes);
      },
      onData: (listener) => void dataListeners.push(listener),
      onClose: (listener) => void closeListeners.push(listener),
      close: () =>
        new Promise<void>((done) => {
          if (closed) return done();
          child.once("exit", () => done());
          child.stdin.end();
          setTimeout(() => child.kill(), 500).unref();
        }),
    });
  });
}

/** Creates a pseudo terminal; an app opens `stream.path` as if it were the board's USB serial port. */
export const createPty = (): Promise<SerialStream> => startBridge(["--pty"]);

/** Opens an existing serial device in raw mode, DTR and RTS asserted. */
export const openSerial = (path: string): Promise<SerialStream> => startBridge(["--open", path]);
