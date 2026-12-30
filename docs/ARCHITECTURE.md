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
- **Web deck** (iPad, phone; `deck-web/`): the Mac app serves the page and is its keyboard, so HID tiles go to the computer
  as `KeyEvent` too. Details: [LINK.md](LINK.md), "Web deck".
- **iPhone and iPad app** (`app-ios/`): the same device side in Swift over the same link and code; its handshake and encryption
  are the Mac app's own (`DeckPultWire`). To the computer it is a web deck.
- **Live tile** (widget/toggle state): plugin → shell → `TileUpdate{page_id, key_id, label, value_text, …}` → device redraws.
- **Edit layout:** editor → shell → `LayoutBegin`, one `LayoutPage` per page, `LayoutCommit`
  → device stores it and switches only on commit, then answers `LayoutState` with the icons it lacks → `IconChunk`s.
  Details, document format and bridge: [EDITOR.md](EDITOR.md).

## Side strips (D-051)
Controls in the free room left and right of a grid (firmware: `deck_ui.c`, "Side strips"; none on round or upright screens or
when the tiles fill the width). No layout page can have the id `@side`, so these messages never mean a tile:

| Direction | Message | Meaning |
|---|---|---|
| host → device | `TileUpdate{@side, volume, progress, toggle_state}` | volume 0..1 (< 0 = the output has no volume control), muted |
| host → device | `TileUpdate{@side, media, value_text, toggle_state}` | `playing`, `paused` (for 5 minutes after a pause) or empty. The Mac app counts Music, Spotify and browsers (a browser's pause shows about 10 s late). `toggle_state`: the host takes the music keys |
| device → host | `EncoderEvent{@side, volume, delta}` | turn by `delta` percent points, ends mute |
| device → host | `EncoderEvent{@side, volume, pressed}` | mute on / off |
| device → host | `KeyEvent{@side, play}`, `KeyEvent{@side, next}` | music keys, only while the host takes them. The Mac app does so for browsers: a media key would open Music when macOS knows no player, as with a muted video |
| device → host | `KeyEvent{@side, lock}` | lock the computer's screen (on DOWN) |
| device → host | `KeyEvent{@side, light}`, `KeyEvent{@side, dark}` | the deck has switched its colours to these (D-059). The Mac app keeps the choice; the Windows app ignores it, and the deck keeps its colours |

The host sends both updates after every `LayoutState` and on every change. Until the first one, and again when the link is
lost, the deck hides volume, mute and lock. Home, dark or light colours and screen off work on the device alone; a computer that sets the deck's colours sets them again when it connects; play/pause and next otherwise are HID media
keys. A firmware without strips answers `UNKNOWN_PAGE`, which the host ignores.

The Windows app asks the computer once a second while a deck is connected. Its players are those Windows lists itself (Spotify,
browsers and others); it never takes the music keys, because Windows hands media keys to browsers too.

## Panels (D-052)
Two panels lie over the page (firmware: `deck_ui.c`, "Panels"): a swipe down opens the weather, a swipe up all pages of the
layout with their names and the icon of their first tile that is no folder. For the swipe and picture code a panel is one
more page with an index no layout page has. One drag never passes the page into the opposite panel.
The opposite swipe closes it, as does a tap (on the pages panel: next to the
buttons, or on the current page). Opening a page there clears the way back. Any page switch by the host closes a panel.
A page that binds up or down itself (`Page.swipes`) keeps its binding and has no panel in that direction.

While apps of two or three computers are connected, the pages panel has a key for each along its bottom and the status bar
names the active one (D-073; round screens have no status bar). A tap chooses the computer; the deck remembers it.

The overview works on the device alone. The weather report comes from the host as `TileUpdate`s of the reserved page id
`@weather`, with ready-made texts in the user's language and units:

| `key_id` | `label` | `value_text` | `icon_id` |
|---|---|---|---|
| `now` | city | temperature; empty = no weather | sign |
| `text` | "Light rain" | | |
| `feel` | "Feels like 2°, wind 5 km/h" | | |
| `h1` … `h5` | hour | temperature | sign |
| `tomorrow` | "Tomorrow" | "-1° – 5°" | sign |
| `time` | "Updated 14:05" | | |

Signs: `clear`, `night`, `partly`, `partly_night`, `cloud`, `fog`, `rain`, `snow`, `storm`. `time` comes last and makes the
deck draw the report. The host sends all fields after every `LayoutState` and every 30 minutes. The deck keeps them in RAM
only, also when the host is gone; a restart forgets them. The Windows app does not send them yet.

A third panel shows a question of the computer with its answer keys (`Question` / `QuestionAnswer`, D-071): see
docs/CLAUDE-QUESTIONS.md.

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
