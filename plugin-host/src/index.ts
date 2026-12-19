// Shared plugin-host CLI entry point: registers all 6 first-party plugins and connects to the host app's
// local loopback WebSocket server using DECKPULT_PLUGIN_PORT and DECKPULT_PLUGIN_TOKEN.
import { PluginBridgeClient } from "./client.js";
import { PluginRuntime } from "./host.js";
import { createClaudeCodePlugin } from "../../plugins/claude-code/index.js";
import { createGeminiPlugin } from "../../plugins/gemini/index.js";
import { createMailPlugin } from "../../plugins/mail/index.js";
import { createSmartHomePlugin } from "../../plugins/smart-home/index.js";
import { createSystemMediaPlugin } from "../../plugins/system-media/index.js";
import { createWindowManagementPlugin } from "../../plugins/window-management/index.js";

export function registerFirstPartyPlugins(runtime: PluginRuntime): void {
  runtime.register(createClaudeCodePlugin());
  runtime.register(createGeminiPlugin());
  runtime.register(createSystemMediaPlugin());
  runtime.register(createWindowManagementPlugin());
  runtime.register(createMailPlugin());
  runtime.register(createSmartHomePlugin());
}

function main(): void {
  const port = Number(process.env.DECKPULT_PLUGIN_PORT ?? "0");
  const token = process.env.DECKPULT_PLUGIN_TOKEN ?? "";
  if (!port || !token) {
    console.error("plugin-host: DECKPULT_PLUGIN_PORT and DECKPULT_PLUGIN_TOKEN are required");
    process.exit(1);
  }

  let client: PluginBridgeClient | null = null;
  const runtime = new PluginRuntime((msg) => client?.send(msg));
  registerFirstPartyPlugins(runtime);

  let stopping = false;
  const shutdown = (code: number) => {
    if (stopping) return;
    stopping = true;
    // A plugin that hangs in `onStop` must not keep the process alive.
    setTimeout(() => process.exit(code), 2000).unref();
    // The plugins first: they may still have settings to save.
    void runtime.stopAll().finally(() => {
      client?.stop();
      process.exit(code);
    });
  };

  client = new PluginBridgeClient(runtime, {
    port,
    token,
    onGiveUp: () => {
      console.error("plugin-host: the DeckPult app cannot be reached, exiting");
      shutdown(1);
    },
  });

  process.on("SIGINT", () => shutdown(0));
  process.on("SIGTERM", () => shutdown(0));
  // One plugin's forgotten rejection must not end the other plugins (Node exits on it by default).
  process.on("unhandledRejection", (reason) => {
    console.error(`plugin-host: unhandled rejection: ${reason instanceof Error ? reason.message : String(reason)}`);
  });
  // The app keeps the other end of stdin open; the system closes it however the app ends, a crash included.
  if (process.env.DECKPULT_PLUGIN_LIFELINE === "stdin") {
    process.stdin.on("end", () => shutdown(0));
    process.stdin.on("error", () => shutdown(0));
    process.stdin.resume();
  }

  client.start();
}

const isMain = process.argv[1]?.endsWith("index.js") || process.argv[1]?.endsWith("index.ts");
if (isMain) main();
