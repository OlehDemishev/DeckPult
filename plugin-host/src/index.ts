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

  client = new PluginBridgeClient(runtime, { port, token });
  client.start();

  const shutdown = () => {
    client?.stop();
    void runtime.stopAll().finally(() => process.exit(0));
  };
  process.on("SIGINT", shutdown);
  process.on("SIGTERM", shutdown);
}

const isMain = process.argv[1]?.endsWith("index.js") || process.argv[1]?.endsWith("index.ts");
if (isMain) main();
