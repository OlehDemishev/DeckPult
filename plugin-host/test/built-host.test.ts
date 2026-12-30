// The built plugin host as its own process, the way the app starts it, against a real loopback WebSocket server.
// Unit tests run the TypeScript sources and cannot see a build that does not start. `npm test` builds first.
import { spawn, type ChildProcess } from "node:child_process";
import { once } from "node:events";
import { cp, mkdtemp, readdir, readFile, rm } from "node:fs/promises";
import { createServer, type AddressInfo } from "node:net";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { afterAll, afterEach, beforeAll, expect, test, vi } from "vitest";
import { WebSocketServer, type WebSocket } from "ws";
import { PluginBridgeClient } from "../src/client.js";
import { PluginRuntime } from "../src/host.js";
import { secretFileName } from "../../plugins/claude-code/hook-server.js";

// Each wait below has a limit of its own, about 5 s, and says what is missing. A test is several of them, and starts a program.
vi.setConfig({ testTimeout: 30_000 });

// scripts/release-mac.sh runs these tests with the Node and the build inside the finished app.
const node = process.env.DECKPULT_TEST_NODE ?? process.execPath;
const built = process.env.DECKPULT_TEST_DIST ?? fileURLToPath(new URL("../dist", import.meta.url));

// A copy far from any `node_modules`, as it will be in the app: the build must not need them.
let dist = "";
beforeAll(async () => {
  dist = await mkdtemp(join(tmpdir(), "deckpult-host-"));
  await cp(built, dist, { recursive: true });
});
afterAll(() => rm(dist, { recursive: true, force: true }));

let cleanup: Array<() => unknown> = [];
afterEach(async () => {
  for (const c of cleanup.reverse()) await c();
  cleanup = [];
});

async function freePort(): Promise<number> {
  const s = createServer().listen(0, "127.0.0.1");
  await once(s, "listening");
  const { port } = s.address() as AddressInfo;
  s.close();
  await once(s, "close");
  return port;
}

async function launch() {
  const home = await mkdtemp(join(tmpdir(), "deckpult-home-"));
  cleanup.push(() => rm(home, { recursive: true, force: true }));
  const hub = new WebSocketServer({ host: "127.0.0.1", port: 0 });
  await once(hub, "listening");
  cleanup.push(() => new Promise<void>((r) => { for (const c of hub.clients) c.terminate(); hub.close(() => r()); }));
  const connected = once(hub, "connection") as Promise<[WebSocket]>;
  const child: ChildProcess = spawn(node, [join(dist, "plugin-host/src/index.js")], {
    // HOME: the hook secret must not land in the real home folder.
    env: { ...process.env, HOME: home, USERPROFILE: home, DECKPULT_PLUGIN_PORT: String((hub.address() as AddressInfo).port),
           DECKPULT_PLUGIN_TOKEN: "test-token", DECKPULT_PLUGIN_LIFELINE: "stdin" },
    stdio: ["pipe", "pipe", "pipe"],
  });
  let output = "";
  child.stdout!.on("data", (d) => (output += d));
  child.stderr!.on("data", (d) => (output += d));
  const exited = once(child, "exit") as Promise<[number | null]>;
  cleanup.push(() => child.kill("SIGKILL"));
  const socket = (await Promise.race([
    connected,
    exited.then(([code]) => { throw new Error(`plugin host ended with ${code}:\n${output}`); }),
  ]))[0];
  const received: Array<Record<string, unknown>> = [];
  socket.on("message", (d) => received.push(JSON.parse(String(d))));
  const message = async (ok: (m: Record<string, unknown>) => boolean) => {
    for (let i = 0; i < 500; i++) {
      const found = received.find(ok);
      if (found) return found;
      await new Promise((r) => setTimeout(r, 10));
    }
    throw new Error(`message did not arrive; got ${JSON.stringify(received)}\n${output}`);
  };
  return { home, child, exited, message, send: (m: object) => socket.send(JSON.stringify(m)) };
}

test("registers all first-party plugins and takes a key press through to one of them", async () => {
  const { home, message, send } = await launch();
  const register = await message((m) => m.event === "register");
  expect(register.token).toBe("test-token");
  expect((register.plugins as Array<{ id: string }>).map((p) => p.id)).toEqual([
    "claude-code", "gemini", "system-media", "window-management", "mail", "smart-home",
  ]);

  const hookPort = await freePort();
  const tile = (actionId: string) => ({ deviceId: "dp-1", pageId: "p", keyId: actionId, pluginId: "claude-code", actionId, params: {} });
  send({ event: "registered", language: "de", devices: [], settings: { "claude-code": { hookPort } } });
  send({ event: "willAppear", ...tile("status") });
  send({ event: "willAppear", ...tile("confirm") });
  await message((m) => m.event === "setTile" && m.valueText === "Bereit");

  const [name, secret] = (await readFile(join(home, ".deckpult", secretFileName(hookPort)), "utf8")).trim().split(": ");
  const answer = fetch(`http://127.0.0.1:${hookPort}/hook/permission`, {
    method: "POST", headers: { [name!]: secret! }, body: JSON.stringify({ session_id: "s", tool_name: "Bash" }),
  });
  await message((m) => m.event === "setTile" && m.valueText === "Freigabe: Bash");
  await new Promise((r) => setTimeout(r, 1100)); // Confirm is ignored in the first second.
  send({ event: "keyDown", ...tile("confirm") });
  expect(await (await answer).json()).toMatchObject({ hookSpecificOutput: { decision: { behavior: "allow" } } });
});

test("loads the bundled Matter controller when it gets a pairing code", async () => {
  const { home, message, send } = await launch();
  await message((m) => m.event === "register");
  // No Matter code, so nothing is looked for on the network.
  // A free hook port: the default one may belong to a DeckPult running on this computer.
  const hookPort = await freePort();
  send({ event: "registered", devices: [], settings: {
    "smart-home": { matterPairingCode: "12345678901" }, "claude-code": { hookPort },
  } });
  const saved = (ok: (s: Record<string, unknown>) => boolean) =>
    message((m) => m.event === "saveSettings" && m.pluginId === "smart-home" && ok(m.settings as Record<string, unknown>));
  await saved((s) => s.matterPairingCode === "");
  await saved((s) => String(s.matterStatus).startsWith("The device was not added"));
  await saved((s) => String(s._matter).length > 100); // The controller ran and made its own fabric.
  expect(await readdir(home)).toEqual([".deckpult"]); // Claude Code's hook secret; no `.matter`.
});

test("ends when the app's end of stdin closes", async () => {
  const { child, exited, message } = await launch();
  await message((m) => m.event === "register");
  child.stdin!.end();
  expect((await exited)[0]).toBe(0);
});

test("stops reconnecting once the app is gone", async () => {
  const port = await freePort();
  await new Promise<void>((resolve) => {
    new PluginBridgeClient(new PluginRuntime(() => {}), { port, token: "t", reconnectMs: 5, maxAttempts: 3, onGiveUp: resolve }).start();
  });
});

test("a failed connection without a close event counts too", async () => {
  // Node.js 22.23.5 on Windows sends only the error.
  let opened = 0;
  class OnlyErrors extends EventTarget {
    constructor() {
      super();
      opened += 1;
      setTimeout(() => this.dispatchEvent(new Event("error")), 1);
    }
  }
  vi.stubGlobal("WebSocket", OnlyErrors);
  try {
    await new Promise<void>((resolve) => {
      new PluginBridgeClient(new PluginRuntime(() => {}), { port: 1, token: "t", reconnectMs: 1, maxAttempts: 3, onGiveUp: resolve }).start();
    });
  } finally {
    vi.unstubAllGlobals();
  }
  expect(opened).toBe(3);
});
