# DeckPult — architecture

```
            ┌──────────────────────── Computer (macOS / Windows) ────────────────────────┐
            │                                                                             │
            │  Native shell (Swift / C# WPF)                                              │
            │   ├─ Transport: USB (CDC) · BLE GATT · Wi-Fi WebSocket   ◄── protobuf ──┐    │
            │   ├─ Action runner (apps, URLs, scripts — allowlist), macro recorder     │    │
            │   ├─ Active-app watcher (per-app profiles), host-slot presence           │    │
            │   ├─ Flasher (esptool), OTA                                              │    │
            │   └─ WebView ─► Editor (Svelte, shared)                                  │    │
            │                                                                          │    │
            │  Plugin host (JS runtime, shared) ◄── local WebSocket JSON ──► shell     │    │
            │   └─ plugins: claude-code, gemini, system-media, mail, windows,          │    │
            │               matter, tuya, home-assistant, (third-party executables)   │    │
            └──────────────────────────────────────────────────────────────────────────┼────┘
                                                                                       │
   OS HID stack ◄──── USB HID (S3/S2/P4) / BLE HID (all) ────┐                          │
                                                             │                          │
            ┌───────────────────── DeckPult device (ESP32) ──┴──────────────────────────┴───┐
            │  Board profile → esp_lcd + esp_lcd_touch → LVGL UI (grid / ring / carousel)    │
            │  Layout store (flash): pages, tiles, icons, HID actions, settings, 3 host slots│
            │  Transport manager: USB · BLE (HID + GATT) · Wi-Fi (OTA, WebSocket)            │
            │  Event bus: touch → HID action locally, or KeyEvent(id) → host                 │
            └────────────────────────────────────────────────────────────────────────────────┘
```

## Key flows
- **Press a HID tile** (hotkey/text/media): handled on the device, sent as HID over USB or BLE. Works with no app (iPad, any PC).
- **Press a host tile** (app/URL/script/plugin): device sends `KeyEvent{page_id, key_id, press}` (the link identifies the
  device) → shell looks up the action
  for this slot+key → runs it (scripts only if allowlisted) or forwards to a plugin.
- **Live tile** (widget/toggle state): plugin → shell → `TileUpdate{page_id, key_id, label, value_text, …}` → device redraws.
- **Edit layout:** editor → shell → `LayoutBegin`, one `LayoutPage` per page, `LayoutCommit`
  → device stores it and switches only on commit, then answers `LayoutState` with the icons it lacks → `IconChunk`s.
  Details, document format and bridge: [EDITOR.md](EDITOR.md).

## Storage split (D-030)
| On the device | On each computer |
|---|---|
| Pages, grid, tiles, labels, colors, icons | Host actions per slot + key (apps, URLs, scripts) |
| HID actions (hotkey, text, media) | Command allowlist (hashes) |
| Settings, 3 host slots, bonding keys | Plugin settings, accounts (IMAP, Tuya keys, HA token) |

## Transports
Priority: USB (if data link present) → BLE → Wi-Fi. One logical session per host; the same protobuf `Envelope` over all
three. Framing, sessions, discovery and Wi-Fi encryption: [LINK.md](LINK.md). GATT uses write/notify characteristics with
chunking. On Wi-Fi the host app is the WebSocket server and the deck connects to it (a browser deck can only be a client).

## Versions
Single product version for all parts. `PROTOCOL_VERSION` exchanged in `Hello`; mismatch → app offers firmware update.

## Testing without hardware
- **Simulator:** the firmware UI layer built for desktop (LVGL + SDL) — renders any board profile's resolution and shape.
- **Virtual DeckPult:** implements the device side of the protocol over WebSocket; scripted presses; used in host/plugin tests.
- **Protocol fixtures:** binary + JSON golden messages decoded/encoded by C++, Swift and C# in CI.
