# DeckPult — Plugin Protocol & Host (Phase 5)

How plugins (`plugin-host/` + `plugins/`, and third-party executables) talk to the DeckPult host app (`app-macos`, `app-windows`). Implements **D-060** through **D-067**.

## Transport & Security

- The host app starts a local WebSocket server bound strictly to **`127.0.0.1`** on an ephemeral port (`0`).
- On launch, the host generates a random 256-bit hex session token and passes `DECKPULT_PLUGIN_PORT` and `DECKPULT_PLUGIN_TOKEN` to the `plugin-host` child process.
- The first message from any client MUST be `register` carrying the exact `token`. Connections without a valid token are closed immediately.
- Plugin settings (tokens, IMAP passwords, Tuya local keys, Home Assistant tokens) live strictly on this computer (`<dataDir>/plugins/<pluginId>.json`) and are **never** sent to any ESP32 device (`D-030`, `D-034`).

## Messages (JSON text frames)

### Plugin → Host

| `event` | Payload | Purpose |
|---|---|---|
| `register` | `{ token, plugins: PluginManifest[] }` | Authenticates and announces installed plugins & their action/settings schemas |
| `setTile` | `{ deviceId, pageId, keyId, label?, iconId?, bgColor?, valueText?, progress?, toggleState? }` | Sends `TileUpdate` to the connected deck |
| `switchPage` | `{ deviceId, pageId }` | Sends `ActivePage` to the connected deck |
| `saveSettings` | `{ pluginId, settings }` | Persists plugin settings on the host |

### Host → Plugin

| `event` | Payload | Purpose |
|---|---|---|
| `registered` | `{ devices: DeviceSummary[], settings: Record<pluginId, object> }` | Confirms registration and sends current devices + saved settings |
| `keyDown` / `keyUp` / `keyLong` | `{ deviceId, pageId, keyId, pluginId, actionId, params }` | Dispatches a tile press bound to a plugin action |
| `encoder` | `{ deviceId, pageId, keyId, pluginId, actionId, delta, layer, pressed, params }` | Dispatches a virtual encoder turn/tap bound to a plugin action |
| `willAppear` / `willDisappear` | `{ deviceId, pageId, keyId, pluginId, actionId, params }` | Notifies when a bound tile becomes active or inactive |
| `settingsChanged` | `{ pluginId, settings }` | Pushes updated plugin settings edited in the UI |

## First-Party Plugins (`plugins/`)

1. **`claude-code`** — Claude Code session status via local hook file/server, PreToolUse Confirm/Cancel/Stop controls, optional AI Hub Bar limits (`D-062`).
2. **`gemini`** — Gemini CLI session status, limits, and generic quick AI prompt action (`D-063`).
3. **`system-media`** — System CPU, RAM, volume, now playing, and playback controls.
4. **`window-management`** — Halves, thirds, maximize, move to next display, minimize all, cycle app windows on macOS and Windows (`D-065`).
5. **`mail`** — Read-only multi-account IMAP over TLS (`node:tls`), unread count, last sender/subject, open mail client (`D-064`).
6. **`smart-home`** — Home Assistant REST API, Tuya Local LAN v3.3 (`node:crypto` + `node:net`, local-only `D-067`), and Matter adapter (`D-066`).
