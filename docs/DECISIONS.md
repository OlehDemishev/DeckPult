# DeckPult — decision log

Settled decisions (Dec 2026, design interview with the owner). Format: decision — reason.
To change one, open a PR that adds a new entry superseding it; do not silently diverge in code.

## Product
- **D-001 Open-source product, GPL-3.0.** Built first for the owner's desk, coded clean enough to publish. GPL keeps forks open.
- **D-002 Name: DeckPult.**
- **D-003 v1 = everything, first reproducing Ulanzi D200X features** (minus its USB-C dock), built in dependency order (SPEC §3).
- **D-004 Hosts: macOS + Windows with full apps.** iPad deferred; it works as a keyboard anyway.
- **D-005 Monorepo**, one shared product version + a separate `PROTOCOL_VERSION`; apps check it on connect and offer a firmware update on mismatch.

## Hardware & firmware
- **D-010 Any ESP32 board with a touch screen**, via board profiles. Support tiers: Tier 1 (owner-tested), Tier 2 (community profiles via PR), Tier 3 ("custom board" mode in the web flasher).
- **D-011 Profiles describe display families** (controller + bus + resolution), not every clone. UI layout class is chosen automatically from screen size and shape.
- **D-012 Display/touch drivers: esp_lcd + esp_lcd_touch** (official Espressif; covers RGB, SPI, QSPI, MIPI-DSI).
- **D-013 Firmware stack: PlatformIO + Arduino core 3.x + LVGL.**
- **D-014 Boards without USB OTG** (C3, C6, classic ESP32) are supported: HID over BLE only, USB for data. Apps state the limitation.
- **D-015 No physical encoders in v1**; on-screen virtual encoders, protocol type "encoder" reserved for hardware later.
- **D-016 USB-powered**; battery later.
- **D-017 The 3D-printed case is a separate project.**
- **D-018 Touch chips are read by small drivers of our own; displays stay on esp_lcd** (narrows D-012). The 7B touch reset sits behind an IO expander, the CST816 does not answer while asleep, and the ST77922 touch has no Espressif component. *(Phase 1)*

## Connectivity & protocol
- **D-020 Transports: USB, BLE (ESP32 has BLE only, no Classic BT), Wi-Fi.** Auto-select: USB if connected, else BLE; Wi-Fi for OTA and remote link.
- **D-021 Protocol Buffers**, one `proto/deckpult.proto`; nanopb on device, swift-protobuf, Google.Protobuf. Debug logs print JSON.
- **D-022 3 host slots.** Switching mode chosen in settings: tile + status-bar indicator, swipe-down shade, or auto (auto only among hosts running the app).
- **D-023 Several DeckPults per computer**, each with its own layout.

- **D-024 On Wi-Fi the host app is the WebSocket server and the deck connects to it**, one `Envelope` per binary message. A browser deck (D-090) can only be a client, so every deck works the same way. *(Phase 0)*
- **D-025 USB data runs over the native USB port next to HID**, as CRC-checked frames between zero bytes, so the text log can share the port. The app opens only ports with Espressif's vendor ID. *(Phase 2)*
- **D-026 The Wi-Fi link is encrypted and authenticated with a random key per deck** (AES-256-GCM, HKDF), which the app hands over by USB or Bluetooth. No TLS: a home computer has no certificate a deck could check, and .NET has no pre-shared-key TLS. *(Phase 2)*
- **D-027 Bluetooth data uses an own GATT service on the keyboard's connection** and carries the same frames as USB. The pairing code protects it; the app neither scans nor pairs. Provisional until R1 is tested on a board. *(Phase 2)*
- **D-028 The ESP32-2424S012 is built without the Wi-Fi link**; its data runs over USB and Bluetooth. Wi-Fi would cost the second firmware slot that safe updates need (D-044), and the estimated free memory is too small for a full layout page. Look at it again if risk test R1 fails. *(Phase 2)*
- **D-029 The computer can turn a deck's screen off and wake it (`ScreenPower`).** Off does what the deck's own "screen off" key does (the first touch only wakes it); nothing is stored, so the next touch and `sleep_after_s` still apply. A new `Envelope` body after the Phase 2 freeze, added without a version bump: older firmware answers "unexpected message" and goes on. Proposed with the Mac app's menu bar panel; merging it is the approval. *(Phase 5)*

## Storage, rendering, security
- **D-030 Hybrid storage.** On device: layout, appearance, HID actions (hotkey, text, media). On each computer: host actions (apps, URLs, scripts, plugins) keyed by slot + action ID. Preset export/import.
- **D-031 Device renders tiles itself (LVGL)** from descriptions; icons uploaded once and cached. Host never streams bitmaps.
- **D-032 Each device has its own layout**; "copy from another device" re-flows automatically.
- **D-033 Grid configurable per page** (3×2 … 8×5), tiles 1×1 / 2×1 / 2×2. Small/round screens: carousel, ring or widget mode (setting).
- **D-034 Device sends IDs, never commands.** Shell/script actions run only from the per-computer allowlist (approve once, stored by hash).
- **D-035 BLE pairing with a 6-digit code on the device screen; signed firmware only.**
- **D-037 New Bluetooth pairings are accepted only while the deck has no paired computer, or in the first 2 minutes after power-on.** Outside that window the deck is not discoverable and refuses to pair. At most 3 computers stay paired; a fourth replaces the oldest. *(Phase 1)*
- **D-036 Built-in icons have ids `sym:<name>`** (for example `sym:play`, the list is in `firmware/src/ui/deck_ui.c`). Every other icon id means an uploaded icon (Phase 3). *(Phase 1)*
- **D-038 Uploaded icons are 256-colour images with alpha, named by their content** (`i-` + SHA-256 prefix, at most 128×128). A third of the memory of 16-bit colour with alpha (the C3 has no PSRAM), shorter Bluetooth uploads, and the deck can say which icons it lacks. *(Phase 3)*
- **D-039 The deck reports its layout (`LayoutState`) and the app can read layout and icons back.** The layout lives on the deck and several computers may edit it: the app pulls what it does not know, and asks the user when both sides changed. *(Phase 3)*

## Host apps
- **D-040 Native shells: Swift (macOS), .NET 8 + WPF (Windows).**
- **D-041 One shared editor (Svelte + TypeScript)** inside WKWebView / WebView2. Shells do tray/menu bar, transports, actions, permissions.
- **D-045 The editor edits a JSON document and talks to the app over a small message bridge** ([EDITOR.md](EDITOR.md)). Pages are protobuf messages in canonical JSON form; files, revisions and sending are the app's job. Edits are saved at once but reach the deck only with "Send to deck" (since D-093 on their own). *(Phase 3)*
- **D-046 The screen's orientation belongs to the layout** (0, 90, 180 or 270 degrees), not to the device settings: grid and tiles are made for one orientation, so both change in one step, with undo and "Send to deck" like every other edit. Turning a layout by a quarter swaps columns and rows and re-flows the tiles. The firmware turns the picture in software; no panel needs to support it. *(Phase 3)*
- **D-047 Swipes (left, right, up, down) belong to each page** (`Page.swipes`), defaulting to next page (swipe left) and previous page (swipe right), with up/down disabled until configured. Each direction can be bound to page navigation (next/previous/back/open page), any HID action sequence (hotkey, text, media), or explicitly disabled. On carousel pages horizontal drags keep scrolling the strip while vertical swipes still fire. *(Phase 3)*
- **D-048 Built-in abstract wallpapers (`wp:<name>`) and page transition style belong to the layout** (`LayoutBegin` / `LayoutState`). Wallpapers are drawn procedurally on the device (LVGL geometric layers) and identically in the editor preview, so 24 bundled themes cost ~1.5 KB of flash and fit even on ESP32-C3 without PSRAM. Page transitions animate the incoming page (`slide`, `fade`, `zoom`, or `none`) over the stationary wallpaper layer. *(Phase 3)*
- **D-049 The Mac app is released as a disk image for Apple silicon with its own Node.js** (carries out D-061; `scripts/release-mac.sh`). The official Node 24 LTS (MIT, its parts under GPL-compatible licences) adds 117 MB to the installed app and about 25 MB to the download. Asking users to install Node would leave plugins off for most of them and make their version our problem; nobody has tested our plugins and matter.js on Bun or Deno; fetching Node at first start would need a download and signature check of our own. No Intel build: Apple's current macOS no longer runs on Intel, and it would double the size or the testing. *(Proposed; merging it is the approval)*
- **D-042 Windows build unsigned in v1** (winget + GitHub Releases); Azure Trusted Signing before a public release.
- **D-043 First run:** install → app flashes the board (bundled esptool) → BLE pairing → starter preset → OS permissions with explanations. Web flasher (ESP Web Tools) also offered.
- **D-073 The user chooses the active computer on the pages panel** (carries out part of D-022) *(proposed)*. The choice is stored as the app's `host_id`. While that computer is away, the one with the best link is active; when it returns, it takes over again. Keystrokes follow the choice and never go to another known computer. No protocol change. Still missing from D-022: several computers over Bluetooth at once, the switching tile, the automatic mode.
- **D-072 How the app sets up a new board** (carries out the second step of D-043) *(proposed)*: Espressif's own esptool (GPL-2.0-or-later, a separate program, version and SHA-256 pinned) writes one complete image per board. The user chooses the board, because the 7B and the ES3C35P have the same chip and memory; the app only refuses a board whose chip or flash size cannot be right. Everything on the board is erased, so it says so first, and asks once more if the board is already one of the user's decks. The images are not signed like the update files of D-053: the app that brings them is, and their SHA-256 is checked before writing. Details: app-macos/README.md, "New boards".
- **D-044 Firmware updates: web flasher + OTA.**
- **D-053 The app updates the deck over its USB link, with signed firmware**: the app brings the firmware; the deck checks the signature itself, writes to its second slot and returns to the old firmware by itself if the new one does not start. Adds messages to the protocol. Details: [FIRMWARE-UPDATE.md](FIRMWARE-UPDATE.md).

## Actions
- **D-050 All 9 action types in v1** (hotkey, text, media, open app/URL, shell/script, multi-action, pages/folders, toggle, widget) + per-app profile switching + macro recorder.
- **D-051 Side strips beside the grid**, the same on every page and not part of the layout: volume and mute on the left; home and lock on the right, or play/pause and next while music is on; screen off below. Shown only where a grid leaves room. They use existing messages with the reserved page id `@side`, so the protocol does not change. Details: ARCHITECTURE.md, "Side strips".
- **D-052 Panels over the page** *(proposed)*: a swipe down opens the weather, a swipe up an overview of all pages; the opposite swipe or a tap closes them. A page that binds up or down itself keeps its binding, also an explicit "nothing", so this only replaces the "up/down disabled until configured" of D-047. If the host shade of D-022 is ever built, it has to share the swipe down with the weather. The weather comes from Open-Meteo through the computer (no account; free for non-commercial use, data CC BY 4.0, named in the window), for a city the user types in; the computer's location is never read. It uses the reserved page id `@weather`, so the protocol does not change. Details: ARCHITECTURE.md, "Panels".
- **D-054 The deck's look follows a watch:** black background, large corners, a dark tint of each tile's colour at rest and the full colour while it is on (or when the computer sends the colour), levels as rings, page dots in the status bar, link icons only while no computer is connected. A pressed key shrinks and springs back; only its background is drawn smaller, so no layer buffer is needed. Inter and Phosphor replace Montserrat and Font Awesome; Apple's own fonts and symbols may not be shipped. All colours sit in one place per program (`deck_ui.c` with `link_ui.c`, the editor's `colors.ts`). A light look is not part of this: it needs a setting that reaches the deck. *(Look approved by Oleh from a mock-up, 2026-12-23)*
- **D-055 A folder grows out of its tile and shrinks back into it**, whatever way it is closed (its back key, a swipe back, home). The page behind darkens meanwhile. Only with the default transition; a layout that asks for zoom, fade or none gets that. The 7B can only copy rows while a frame is shown, so there the page is uncovered in the same window instead of being scaled; the ESP32-C3 has no memory for page pictures and keeps its old change. A touch during the animation ends it and reaches the tile under the finger.
- **D-056 Keys follow the computer without a message of their own:** a device key with the single action play/pause is lit, with the pause icon, while the computer plays; a mute key is lit while the sound is off. The state is the one the side strips get (D-051), so nothing changes in the protocol. The microphone and the clock with its date are tiles of the plugin `system-media`.
- **D-057 A folder tile can show live values:** the computer binds a plugin action to it like to a widget, and the tap still opens the page on the deck. A tile whose `value_text` is `month:<YYYY-MM-DD>/<first weekday, 0 = Monday>` is drawn as that month by the deck; alone on a page it has arrows for the other months, in a small tile only the day shows. No protocol change; older firmware shows the text. *(Oleh asked for it on 2026-12-23)*
- **D-058 Light colours are a setting of each deck, sent by the computer** (`SettingsUpdate.light`, kept on the deck; dark until set). An added optional field, no version bump: older firmware ignores it. The Mac app offers dark, light, or the same as the Mac; the deck itself knows only light or not. Both sets of colours are in `deck_theme.c`; built-in wallpapers keep their shapes on a light ground. *(Oleh asked for it on 2026-12-23; merging it is the approval of the field)*
- **D-059 A key in the right side strip switches between dark and light colours.** The deck changes and keeps them itself, also without a computer, and says what was chosen (`KeyEvent{@side, light}` or `dark`); no protocol change. The Mac app offers for each deck: like the Mac, by hand, or on a schedule with two times. With fixed colours the key changes the setting; otherwise the choice holds until the next automatic change, as in macOS. *(Oleh asked for it on 2026-12-25)*

## Plugins & integrations
- **D-060 Plugins are separate processes talking to the host app over local WebSocket (JSON)**, protocol modelled on the Stream Deck SDK; Stream Deck plugin compatibility is a v2 goal.
- **D-061 First-party plugins in TypeScript, run in one shared plugin host** (JS runtime shipped once with the app). Third parties may ship any executable.
- **D-062 Claude Code plugin works standalone** (hooks for status; PreToolUse hook for Confirm/Cancel); AI Hub Bar, if installed, adds precise limits.
- **D-063 Gemini plugin:** limits, Gemini CLI sessions, quick AI prompt (generic "AI prompt" action for any AI).
- **D-064 Mail via IMAP**, several accounts, read-only.
- **D-065 Window management: own code** for macOS and Windows (independent of the owner's Dexterity project; code may be borrowed, both GPL).
- **D-066 Smart home: Matter (matter.js) + Tuya local LAN + Home Assistant.** No native HomeKit (Mac Catalyst + App Store only) and no Google Home APIs (Android/iOS only) — both reached through Matter multi-admin. Xiaomi in the next batch.
- **D-067 Tuya: local LAN only** (no cloud fallback), with an in-editor wizard for obtaining local keys.
- **D-068 v1 presets:** macOS, Windows, Developer, Claude Code & AI, Windows management, Media, Smart home. GitHub gallery from first release.
- **D-069 The deck asks only when Claude Code itself asks for permission** (`PermissionRequest` hook; replaces the PreToolUse hook of D-062). The question is open in Claude and on the deck at once and the first answer counts. No answer on the deck, a timeout or closing DeckPult decides nothing. PreToolUse fired for every tool call, so an unattended deck denied all work after 2 minutes. While a request waits, the deck opens the page with its Confirm tile and then returns to the page the app knows last. *(Approved by Oleh, 2026-12-22)*
- **D-071 The deck shows the question Claude asks at the end of a turn**, with its one or two answers (docs/CLAUDE-QUESTIONS.md). It answers only the session that is proven to be in view in Claude; for another one there is a key that opens it. A question never takes the page away: the Claude tile turns orange, and the question opens by itself only on pages with Claude's tiles. New optional messages `Question` / `QuestionAnswer`, sent only to a deck with `Capabilities.questions`; the protocol version stays. *(Look approved by Oleh, 2026-12-22)*

## Languages
- **D-070 English source; German and Ukrainian in v1; no Russian** (free product). All strings via i18n files. Later: ES, ZH-Hans, FR, PT, JA.

## Other devices as decks
- **D-090 iPad (and any tablet/phone) as a DeckPult deck via a web deck (PWA).** Built right after Phase 3, in parallel with Phases 4–6. It is a virtual DeckPult with a UI: same protocol over WebSocket, same layouts, appears as one more device (D-023). iOS apps cannot act as a Bluetooth keyboard, so every action — hotkeys included — is executed by the host app; the host app must be running. A native SwiftUI app only if the PWA proves insufficient. (D-004 is unchanged: iPad as a *controlled host* stays deferred.)
  - Goal (Oleh, 2026-12-22): a phone replaces the ESP32 board for people who do not want to bother with hardware, with everything the deck can do. That includes the smart home: the list of devices, opening a lamp, brightness, white, colours, timers.
  - It uses the same smart home as the deck, on the computer: devices and keys are added once in the desktop app and never copied to the phone. As planned today the actions run on the computer, so it has to be on.
  - Store app or web page, answered on 2026-12-27: a native app on iPhone and iPad (D-092), the web deck on everything else.
  - *Open, not decided:* should lamps also work from the phone while the computer is off? That would need the lamp code and the keys on the phone.
- **D-091 The Mac app serves the web deck itself and pairs it with a QR code** *(proposed)*. Same port as the Wi-Fi link, no hosting and no account; the key is in the part of the address a browser never sends. The page has to be plain HTTP: a computer in a home network has no certificate a tablet trusts. So the browser offers no WebCrypto (the page brings `@noble/ciphers`), no service worker and no wake lock: without the computer the page does not open, and the tablet's own auto-lock must be off. Keys are pressed by the computer from the pages it sent, so the protocol does not change. Details: [LINK.md](LINK.md), "Web deck".
- **D-092 iPhone and iPad get a native SwiftUI app** *(proposed; asked for by the owner on 2026-12-27)*. The web deck did not feel like an app (D-090 left this open): Safari's bars, no way to keep the screen on, an address to find again. One app with a layout for each: iPad like the large deck, upright iPhone with its controls under the thumb. It pairs with the same QR code and uses the same link and board id `web-deck` as the web deck, so neither the protocol nor the Mac app changes, and it only acts on the computer it was paired with. The web deck stays for all other devices.
- **D-093 Edits reach the deck on their own** *(proposed; asked for by the owner on 2026-12-27, changes a part of D-045)*. The editor sends about a second after the last change, as Ulanzi Studio does, so a page is built while looking at the deck. Errors and conflicts still wait for the user, and a layout changed elsewhere is never overwritten without asking. The whole layout is sent each time: the protocol is frozen and has no message for one tile.

## Process
- **D-080 Built by the agent team:** Fable orchestrates/reviews; Opus — firmware, BLE, Swift, C#; Gemini — editor, plugins, presets, translations.
- **D-081 Test without hardware from day one:** LVGL simulator, virtual DeckPult, shared protocol fixtures.
- **D-082 Hardware checks (changed 2026-12-30 by the owner):** the agent checks on a connected board itself; a merge does not wait for the owner, hand checks are collected on one list. Windows app tested over SSH on the owner's Windows laptop + manual check; CI builds every PR.
