# DeckPult — v1 specification

## 1. Product

An open-source (GPL-3.0) desk controller: an ESP32 board with a touch screen shows a grid of configurable tiles; pressing
a tile sends a hotkey, types text, runs an action on the computer or controls a plugin (Claude Code, smart home…).
Reference product: Ulanzi D200X. v1 reproduces its software feature set (not its USB-C dock) and adds DeckPult's own
features.

Target users: anyone with an ESP32 touch board — developers, creators, smart-home users.
Hosts: macOS and Windows (full app). iPad and any other device: works as a Bluetooth/USB keyboard only (no app).
Decks: ESP32 boards, plus iPhone and iPad with an app of their own and any other tablet or phone through the web deck (Phase 3b).

## 2. v1 scope

### Device (firmware)
- Runs on many ESP32 boards via board profiles (see `docs/BOARDS.md`). Tier 1: Waveshare 7B, LCDWIKI ES3C35P, ESP32-2424S012.
- Tile grid configurable per page (3×2 … 8×5, default depends on screen class); tiles 1×1, 2×1, 2×2.
- Small / round screens: carousel, ring or single-widget mode (selectable; default ring for round, carousel for small).
- Pages and folders; on-screen virtual encoders (drag to change, tap to switch layer).
- Device renders tiles itself (LVGL) from descriptions sent by the host; icons are uploaded once and cached in flash.
- Transports: USB (HID keyboard + data), BLE (HID keyboard + GATT data), Wi-Fi (OTA + network link to host). Auto-select.
- 3 host pairing slots; switching mode selectable in settings: tile, swipe-down shade, auto (auto only among hosts running
  the DeckPult app).
- Screen behaviour: brightness, sleep after N min (first touch only wakes), screensaver (clock / Claude status / photo),
  status bar (host, link type, time), night dimming schedule.
- BLE pairing with 6-digit code on screen; signed firmware; OTA.

### Actions (all in v1)
1. Hotkey (HID) 2. Type text (HID) 3. Media keys 4. Open app / URL 5. Shell command / script 6. Multi-action with delays
7. Pages / folders 8. Two-state toggle 9. Widget tile (live data from host/plugin).
Plus: per-app profile auto-switching, macro recorder, virtual encoders.

### Host apps
- macOS: Swift shell (menu bar). Windows: .NET 8 + WPF shell (tray), unsigned in v1.
- Shared editor (Svelte) inside WKWebView / WebView2: configure everything — devices, pages, tiles, icons, actions,
  plugins, presets, settings.
- Built-in flasher (bundled esptool) + web flasher (ESP Web Tools) for users without the app.
- First run: install app → flash board over USB → BLE pairing with code → choose starter preset → grant OS permissions
  (Accessibility / Input Monitoring on macOS) with an explanation of each.
- Multiple DeckPults per computer, each with its own layout. Each device has its own layout; "copy from another device"
  re-flows the grid automatically.

### Plugins (TypeScript, run in the shared plugin host)
- Claude Code: session status via hooks; Confirm / Cancel / Stop through the PermissionRequest hook (D-069); usage limits (from AI Hub Bar
  if installed — optional bonus).
- Gemini: limits, Gemini CLI session status, quick AI prompt (generic "AI prompt" action).
- System & media: volume, play/pause, CPU/RAM, now playing.
- Mail: IMAP, several accounts, read-only (unread count, last sender + subject, open mail client).
- Window management: halves/thirds, maximize, move to other display, minimize all, cycle app windows (own code, mac + win).
- Smart home: Matter controller (matter.js, multi-admin), Tuya local LAN (LSC etc., key wizard), Home Assistant.

### Presets (bundled + GitHub gallery)
macOS system, Windows system, Developer (git, VS Code, Xcode, terminal), Claude Code & AI, Windows management,
Media & audio, Smart home & lights.

### Languages
English (source), German, Ukrainian. No Russian. Later: ES, ZH-Hans, FR, PT, JA (fonts for CJK loaded per language).

### Out of scope for v1
iPad as a controlled host (the iPad as a *deck* is in scope, Phase 3b); native HomeKit (impossible outside Mac App Store — use Matter); Google Home APIs (mobile-only — use Matter);
Xiaomi Mi Home (next batch); creative-app and office presets (next batch); physical encoders (protocol already supports
them); battery operation; Windows code signing; Stream Deck plugin compatibility; the 3D-printed case (separate project).

## 3. Phases

Phases 0–2 are sequential. After Phase 2 the protocol is frozen and firmware / macOS / Windows / editor / plugins proceed
in parallel. 🔧 = hardware gate (Oleh confirms on the real board before merge).

| Phase | Deliverables | Done when |
|---|---|---|
| **0. Foundation** | Monorepo, CI (GitHub Actions: firmware envs, Swift, C#, editor), `deckpult.proto` v0, code generation for C/Swift/C#, protocol fixtures, LVGL simulator on Mac, virtual DeckPult, i18n scaffolding | CI green; simulator shows a placeholder grid; fixtures pass in 3 languages |
| **1. Firmware base** 🔧 | Board profile loader; display + touch on all three Tier 1 boards (RGB / QSPI / SPI); tile grid; settings storage; HID over USB (S3) and BLE (all) | On each Tier 1 board: grid visible, touch accurate, one tile sends ⌘+Space over USB (S3 boards) and over BLE (all) |
| **2. Link + shells** 🔧 | Protocol over USB, BLE GATT, Wi-Fi WebSocket; transport auto-select; macOS and Windows shells connect and exchange Hello/Ping; **risk test R1: GATT data while macOS/Windows hold the HID connection** | Both apps show the connected device on all three transports; R1 answered with evidence |
| **3. Editor + layout** 🔧 | Svelte editor in both shells; device preview with real shape; layout + icon upload; per-device layouts; multiple devices | Layout edited on Mac and on Windows appears correctly on all Tier 1 boards |
| **3b. Web deck (PWA)** | After Phase 3, parallel to 4–6: browser/PWA deck for iPad, Android tablets, old phones; built on the virtual DeckPult + editor components; all actions run on the host. Goal: a phone replaces the ESP32 board for people who do not want hardware, with everything the deck can do, the smart home included (device list, lamp page, brightness, white, colours, timers); devices and keys stay in the desktop app. Then a native app for iPhone and iPad (D-092). Open: lamps while the computer is off (D-090) | On Oleh's iPad mini the deck shows his layout and every press reaches the Mac app (D-090) |
| **4. Actions** (partly 🔧) | All 9 action types, pages/folders, toggles, widgets, virtual encoders, per-app profiles, macro recorder, command allowlist, preset export/import | Each action type has an automated test (virtual deck) and a manual check on one board |
| **5. Plugins** (🔧 lights) | Plugin host; plugins: system/media, Claude Code, Gemini, mail, windows, Matter, Tuya, Home Assistant | Each plugin passes tests against mocks; Tuya verified on Oleh's LSC lights |
| **6. Product polish** 🔧 | 3 host slots + switching modes, OTA, built-in + web flasher, first-run flow, presets, DE/UK translations, screen behaviour settings, docs | A fresh user goes from unboxing to working deck on Mac and Windows following only the app |

## 4. Risks (check early)

| ID | Risk | Where it is tested |
|---|---|---|
| R1 | macOS/Windows may block access to our GATT service while the OS owns the HID connection | Phase 2, first task |
| R2 | ESP32-C3 (no PSRAM, 400 KB SRAM) running LVGL + BLE HID + GATT at once | Phase 1 on ESP32-2424S012 |
| R3 | ST77922 over QSPI frame rate / tearing on ES3C35P | Phase 1 |
| R4 | Icon upload speed over BLE | Phase 3 (fallback: upload over USB/Wi-Fi, BLE only for small updates) |
| R5 | Tuya local keys require a Tuya IoT developer account — UX of the key wizard | Phase 5 |
| R6 | Windows SmartScreen warning for unsigned app | Accepted for v1, documented in README |
| R7 | Font size for future CJK languages on 16 MB flash | Later; fonts loaded per selected language |
