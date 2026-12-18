# Status

<!-- summary:start -->
**Stage:** Phase 5 (plugins) complete on `feat/phase-5-plugins`; next: Phase 3b (Web Deck PWA) or Phase 6 (Product Polish)
**Updated:** 2026-12-18

**Now:**
- Phase 3 polish on `feat/phase-3-polish` (`8bc77d0`); `feat/orientation` holds only the orientation work
- Phase 4 complete on `feat/phase-4-actions` (`a8022ef`, `05a49da`) and flashed on ES3C35P: all 9 action types, per-app auto-switching, Macro Recorder, JSON preset export/import, live widgets, virtual encoders
- Phase 5 complete on `feat/phase-5-plugins`: local WebSocket plugin protocol (`docs/PLUGINS.md`), zero-runtime-dep `plugin-host/` runtime with fault isolation, all 6 first-party plugins (`claude-code`, `gemini`, `system-media`, `window-management`, `mail`, `smart-home`), macOS `PluginHub` + `PluginProcessLauncher`, Windows plugin action & bridge support, and editor plugin action picker + Plugins settings modal

**Next:**
- Phase 3b (Web Deck PWA for iPad / tablets / phones) or Phase 6 (Product Polish: 3 host slots, OTA, flasher, first-run wizard, screen behavior settings)
- Hardware gates on 7B and ESP32-2424S012 + risk test R1 on Windows before merging into `main`

**Needs Oleh:**
- 🔧 Connect the 7B and ESP32-2424S012 for hardware gates and confirm "на экране ок" in pull/3, pull/4 and pull/5
- Run the Windows tray app once on the Windows laptop
- Decide on .NET 8 (D-040): its support ended in November 2026
- Before the first Windows release: decide on a GPL linking permission for Microsoft's Windows SDK library (needed for
  Bluetooth), or have the app call Windows without that library
- Before release: request an own USB product ID from Espress

## 2026-12-18 — Push Phase 3 polish, Phase 4 and Phase 5 for review (branch `feat/phase-5-plugins`)

Done: the polish commit moved off `feat/orientation` to `feat/phase-3-polish`; three stacked PRs opened: pull/23 (polish), pull/24
(Phase 4), pull/25 (Phase 5).
Checked: on each of the three commits: gen-proto --check, i18n, boards, virtual deck, editor, simulator (115 tests), firmware for all
three boards, macOS and Windows tests (348): all green. Read for secrets, Russian text and new dependencies: none found.
Left: no line-by-line review. Open points are in the PRs: light theme removed; shell approval is a button in the editor web view;
plugin passwords and tokens are plain JSON; plugin setting labels are hard-coded English; nothing confirmed on a board.
if (github.com/espressif/usb-pids)
<!-- summary:end -->

## 2026-12-18 — Phase 5: Plugin host & 6 first-party plugins (branch `feat/phase-5-plugins`)

Done:
- Defined the local loopback WebSocket plugin protocol in `docs/PLUGINS.md` (zero changes to `proto/deckpult.proto`, strict `127.0.0.1` binding with random per-session token, local-only settings/credentials per `D-030`/`D-060`).
- Implemented `@deckpult/plugin-host` (`plugin-host/`, zero runtime npm dependencies, Node >= 22.12) with per-plugin fault isolation and automatic reconnect.
- Implemented all 6 first-party plugins in `plugins/`:
  - `claude-code` (`D-062`): loopback HTTP hook server (`127.0.0.1:47832`) for `PreToolUse` Confirm/Cancel/Stop + AI Hub Bar limits reader.
  - `gemini` (`D-063`): CLI status/limits widget + Quick AI Prompt launcher.
  - `system-media`: CPU, RAM, Volume dial/meter, Now Playing + playback controls.
  - `window-management` (`D-065`): halves, thirds, maximize, next display, minimize all, cycle windows (macOS & Windows).
  - `mail` (`D-064`): zero-dep read-only IMAP4rev1 over `node:tls`, multi-account unread counts + last From/Subject.
  - `smart-home` (`D-066`, `D-067`): Home Assistant REST toggle/dimmer/scene, Tuya Local LAN v3.3 (AES-128-ECB + CRC32 over TCP 6668, strictly local-only), Matter adapter.
- Integrated `PluginHub` (loopback RFC 6455 WebSocket server on `NWListener`) + `PluginProcessLauncher` + `ActionEngine` routing + `EditorBridge` `plugins.*` RPCs in `app-macos/`, and matching `HostAction` (`kind: "plugin"`) + `EditorBridge` support in `app-windows/`.
- Added plugin action picker in `HostActionEditor.svelte`, `PluginsDialog.svelte` settings modal (with copyable Claude Code `~/.claude/settings.json` hook snippet), toolbar `Plugins` button, and i18n strings in `en`/`de`/`uk`.
Checked: `plugin-host` typecheck + 8 tests + build, `editor` svelte-check (0 errors/warnings) + 196 tests + build, `app-macos` full Swift test suite (all green) + `DeckPult` build, `app-windows` 347 xUnit tests (0 failed, 1 skipped), `check-i18n.py` (586 keys in 3 languages), `check-boards.py`. No firmware re-flash required.
Left: Phase 3b (Web Deck PWA) or Phase 6 (Product Polish).

## 2026-12-18 — Phase 4: Host actions, encoders, widgets, auto-switch, Macro Recorder (branch `feat/phase-4-actions`)

Done:
- Implemented all 9 action types across firmware (`TILE_KIND_ENCODER` + `EncoderEvent`), macOS/Windows apps (`ActionEngine`, SHA-256 shell allowlist, `NSWorkspace` auto-switching, live widgets, host two-state toggles), and editor (Macro Recorder, JSON preset export/import, `HostActionEditor`, `WidgetEncoderEditor`).
Checked: all 3 firmware boards + flashed on ES3C35P, simulator, virtual-deck, editor, macOS Swift, Windows xUnit.

## 2026-12-18 — Phase 3 polish: UI redesign, presets, swipes, wallpapers, TE VSync (branch `feat/orientation`)

Done:
- Redesigned tile look (hardware accent strip, crisp borders, dark studio palette) and editor layout/sidebar; fixed page deletion.
- Added 8 starter preset packs (creator: video, audio/podcast, streaming/OBS, photo/design; professional: developer, AI workflow, office/meetings, system/media) in `presets/` and the editor preset dialog.
- Added configurable 4-way swipe bindings per page (`D-047`, default left/right page navigation, editable to next/prev/back/open-page/HID/none) across protocol, firmware, simulator, apps, virtual deck and editor.
- Added 24 procedural abstract wallpapers and page transitions (`D-048`: slide, fade, zoom, none) cached in PSRAM on S3 boards, persistent 48-slot icon cache, 60 MHz QSPI + hardware TE VSync (`GPIO 42`) with scan-order framebuffer on ES3C35P, and interactive 1-to-1 finger-tracked swipes with cancel/rubber-band.
Checked: all 3 firmware boards (`es3c35p`, `waveshare-7b`, `esp32-2424s012`), 115 simulator tests (ASan/UBSan), 187 editor tests + build, 130 virtual-deck tests, macOS Swift tests, 346 Windows xUnit tests, i18n (494 keys in en/de/uk), board profiles. Flashed and verified on ES3C35P.
Left: finer swipe frame-pacing polish deferred; moving on to Phase 4 (host-side actions).

## 2026-12-17 — Orientation firmware on the ES3C35P (branch `feat/orientation`)

Done: commit d03587a (Bluetooth timeout fix and rotation) written to the ES3C35P.
Checked: flash hash verified; the deck links over USB and Bluetooth; layouts with rotation 90 are accepted. After one Bluetooth disconnect
17 s after the app started (cause unknown, back in 2 s), no drop in the next 6 minutes; before the fix "idle" drops came every 2 to 34 minutes.
Left: Oleh has not confirmed the turned picture and touch; a longer Bluetooth run. A redesign of the editor and the tile look, not by this
session, is uncommitted in this worktree and is not in the flashed firmware.


## 2026-12-17 — Screen orientation (branch `feat/orientation`)

Done: the layout says how the deck stands (0, 90, 180, 270 degrees, D-046): protocol, firmware (picture turned in software, touch by
LVGL), both apps, virtual deck, editor ("Whole deck" > "Orientation"; tiles are laid out again when they no longer fit).
Checked: all three firmware builds; 113 simulator, 169 editor, 129 virtual-deck, 178 macOS and 345 Windows tests; i18n, boards.
Left: not flashed and not seen on any board; speed of the turned picture on the 7B unknown. Next task, not started: a tile that opens an app
and switches the deck to a page (owner's example: open Claude, show the page with its commands).


## 2026-12-17 — Join Phase 3 and try it on the ES3C35P (branch `feat/phase-3-integration`)

Done: firmware, macOS app, Windows app and editor of Phase 3 in one branch. With the real ES3C35P the Mac app read the deck's
layout and icons back and the editor inside the app shows them. Fixed on the way: uploaded icons that arrive after the layout
never appeared in the editor; large ones were hidden instead of scaled down; the label of the send button was hardly readable.
The geometry references now cover uploaded icons (case `pictures`), and the editor matches the firmware on all three boards.
Checked: 145 editor, 177 macOS, 343 Windows (1 skipped), 129 virtual-deck and 105 simulator tests; i18n, boards, generated code.
On the ES3C35P the screen looks the same as the editor's preview (owner).
Found and fixed: the deck dropped the Bluetooth data link after 1 to 10 minutes although pings arrived. It took the time before
receiving, so an envelope one millisecond newer made the silence "negative", which read as a very long one. The computer
noticed 15 s later and opened the link again; keys were not affected. Not yet flashed.
The editor sent a changed layout and a new icon to the real deck over USB (0.6 s).
Found by the owner and fixed: tile labels and page names could not be changed, the text field put the old text back while typing.
Component tests now cover it (149 editor tests; new dev dependency happy-dom, MIT).
Left: icons over Bluetooth and Wi-Fi, the Windows app on Windows, the other two boards.

## 2026-12-17 — Icons and layouts on the ES3C35P (branch `feat/phase-3-firmware`)

Done: the Phase 3 firmware runs on the real ES3C35P. Only the app partition was written, so the Bluetooth bond survived.
Checked over USB with the mock host: a layout of 2 pages (103 ms) and 5 icons, 16 864 bytes in 593 ms for the largest
(21 to 31 KB/s up); layout and icons read back identical, also after a restart; `LayoutState` listed the missing icons
correctly. Icon images land in PSRAM (103 KB used); internal memory free at boot 32 332 bytes, largest block 23 540.
99 simulator tests, six firmware environments.
Left: 🔧 how the icons look on the screen (owner), large sends over Bluetooth and Wi-Fi, the 7B and the ESP32-2424S012.

## 2026-12-17 — Risk test R1 on macOS (branch `feat/phase-3-macos`)

Done: ES3C35P with the Phase 2 firmware and the Mac app on macOS 27.3. The app opened the deck's GATT data service while macOS
held the same connection as a keyboard: Hello, HelloAck and pings went through for minutes without USB, MTU 527, keys kept working
(confirmed by the owner). USB: the app found the deck and said Hello within 50 ms. So D-027 holds on macOS.
Found: the first set-up attempt ran while the pairing code was being typed and the next came after 30 s; now after 5 s.
A full-image flash erases the deck's pairing keys; then the computer must forget the deck before it can pair again (status 706).
Left: reconnecting with the app after a power cycle, R1 on Windows, steps 10 and the C3 board.

## 2026-12-17 — Editor, layout and icon definition (branch `feat/phase-3-editor-protocol`)

Done: `docs/EDITOR.md` (layout document, keeping computer and deck in step, icon format, bridge between editor and app);
protocol additions `LayoutState`, `LayoutPageRequest`, `IconRequest` and two error codes (no field changed, version stays 1);
generated code and fixtures; golden icons in `tests/icons`; the virtual deck and the mock host speak all of it.
Decisions D-038, D-039, D-045.
Checked: 128 virtual-deck tests, 228 Windows tests, 112 macOS tests, 53 simulator tests, generated code.
Left: firmware, both apps and the editor (own branches). New dependency of the virtual deck: @noble/hashes 2.5.0 (MIT).

## 2026-12-17 — Join the Phase 2 branches (branch `feat/phase-2-integration`)

Done: merged the virtual deck, firmware, macOS and Windows branches of Phase 2 (pull/7 to pull/13) into one branch, the base
of Phase 3. The only conflict was this journal. The branches themselves stay open for their own review.
Checked: i18n, board profiles, generated code; macOS, Windows, simulator and virtual-deck tests; all firmware envs.
Left: merges into `main` only after the hardware gates of pull/3 to pull/5.

## 2026-12-17 — One large message at a time in the mock host (branch `feat/phase-2-virtual-deck-link`)

Done: the mock host confirms each layout page and the commit with a Ping before it goes on (LINK.md rule 7).
Checked: 98 vitest tests, typecheck, generated code up to date.
Left: the apps follow the same rule when they learn to send layouts.

## 2026-12-17 — Virtual deck on the new link layer (branch `feat/phase-2-virtual-deck-link`)

Done: the virtual deck and the mock host follow `docs/LINK.md`: encrypted Wi-Fi, USB frames behind a pseudo terminal
(`deck --pty`), several links per deck, Wi-Fi set-up over USB. Plain Wi-Fi only with `--insecure` on loopback.
Fixed: `tools/virtual-deck/bin/` was hidden by the root `.gitignore`, so `npm run deck` did not work on a fresh clone.
Checked: 97 vitest tests, among them all golden examples and two runs through a real pseudo terminal.
Left: no mDNS search (uses the address from `WifiConfig`); no Bluetooth link.

## 2026-12-17 — Windows app talks to decks over Bluetooth (branch `feat/phase-2-windows-ble`)

Done: the Windows app finds paired decks that Windows is connected to, subscribes to the data service of `docs/LINK.md` and
opens the same session as over USB. It never scans and never pairs. Wi-Fi can be set up over Bluetooth too. Three
tests that failed now and then under load are fixed. No new NuGet packages; the Windows projects now target
`net8.0-windows10.0.17763.0` (Windows 10 1809), which adds Microsoft's `Microsoft.Windows.SDK.NET.dll` to the app.
Checked: 218 xUnit tests on macOS, 96 runs in a row under load; the GATT code compiles on macOS, the WPF part only in CI.
Left: the GATT code has never run on Windows or against a board. `Microsoft.Windows.SDK.NET.dll` has its own Microsoft licence;
whether the app may ship it under GPL-3.0 without an extra permission must be decided before the first Windows release.

## 2026-12-17 — Windows app connects to decks (branch `feat/phase-2-windows-link`)

Done: the Windows app has the same links as the Mac app: USB ports with Espressif's vendor ID, encrypted Wi-Fi server,
tray entries per deck, Wi-Fi set-up window. Link keys are protected with DPAPI. No new packages.
Checked: 187 xUnit tests on macOS; the WPF part is built by CI.
Left: never run on Windows: COM ports, DPAPI, mDNS, firewall prompt, tray and window need the laptop; no real board.

## 2026-12-17 — Mac app talks to decks over Bluetooth (branch `feat/phase-2-macos-ble`)

Done: the Mac app finds decks that macOS is connected to (it asks every 3 s; it never scans and never pairs), subscribes to
the data service of `docs/LINK.md` and opens the same session as over USB. Wi-Fi can be set up over Bluetooth too.
Bluetooth that is off or not allowed affects only Bluetooth links.
Checked: 112 Swift tests, among them 18 for Bluetooth with a fake system side; the built app starts and reaches "powered on".
Left: never run against a board. Started from a terminal, the app first restarts itself through an undocumented macOS
function, because macOS otherwise ends it when it uses Bluetooth; a signed `.app` bundle will not need that. The
Bluetooth permission text is English only until that bundle exists.

## 2026-12-17 — Fix the macOS test crash in CI (branch `feat/phase-2-macos-link`)

Done: the app's tests crashed (signal 10) in CI when a serial port was opened. Debug builds of Swift 6.3 (Xcode 26.4 to 26.6)
miscompile an async closure that returns a tuple with an existential inside a `Result`; the closure now returns a struct.
Checked: in CI with Xcode 26.6 the old code crashed in 8 of 8 runs, the same rewrite in 0 of 8. Xcode 26.0 to 26.3, release
builds and the local Swift 6.4 never crashed.
Left: nothing.

## 2026-12-17 — macOS app connects to decks (branch `feat/phase-2-macos-link`)

Done: the Mac app finds decks on USB (Espressif ports only) and accepts them over encrypted Wi-Fi, shows them in the menu,
and has a window to set a deck up for Wi-Fi. Link keys are in the Keychain. Bluetooth has its place but no code yet.
Checked: 94 Swift tests; the running app exchanged Hello, HelloAck and Ping/Pong with the virtual deck behind a pseudo
terminal; the app's Wi-Fi server did the same with the virtual deck on loopback for 17 s.
Left: not seen by eye (menu, set-up window); no real board; Keychain, Bonjour and the macOS network prompts not exercised;
no way yet to remove a deck that is not connected by cable.

## 2026-12-17 — Firmware exchanges data over Bluetooth (branch `feat/phase-2-firmware-ble`)

Done: the deck offers the data service of `docs/LINK.md` next to its Bluetooth keyboard, only on an encrypted and authenticated
connection. Key reports go first; app data is sent with the room that is left. Wi-Fi can be set up over Bluetooth. The
simulator runs the same code, with lost pieces, full buffers and reconnects in the tests. R1 steps are in
`firmware/README.md`.
Checked: 53 simulator tests (ASan/UBSan), all six firmware builds without warnings. The round board keeps 608 KB of flash.
Left: no board has run this. To check with R1: NimBLE stores 8 subscriptions for all paired computers, and three paired
computers may need 9; the deck would then forget the oldest computer (D-037 promises three). This was so before this change.

## 2026-12-17 — USB and Wi-Fi links in the firmware (branch `feat/phase-2-firmware-link`)

Done: frames on the USB data port, shared safely with the log; encrypted Wi-Fi link with mDNS, back-off and settings in
NVS; one link manager for all transports (best link, Hello / Ping, 15 s timeout, interrupted uploads); Wi-Fi icon; key
events go to the host. The same code runs in the simulator, which can also open a pseudo terminal (`--pty`).
New simulator-only dependency: mbedTLS 3.6.7 (Apache-2.0).
Checked: CTest 51/51 with ASan and UBSan (golden examples, lost and damaged frames, a real pseudo terminal session), six
firmware builds without warnings. Nothing was run on a board.
Left: the ESP32-2424S012 is built without the Wi-Fi link: the image is 108 KB larger than its app slot, and the estimated
free memory (40-60 KB) is too small for a full layout page. USB ports, joining a network, mDNS and free memory need boards.

## 2026-12-17 — Link layer definition (branch `feat/phase-2-link-protocol`)

Done: `docs/LINK.md`: sessions, USB frames that share the port with the text log, Wi-Fi discovery, encryption with a key
per deck (D-025, D-026); protocol additions `WifiConfig`, `WifiStatus`, `HelloAck.host_id` (no version bump: nothing
was released); golden examples in `tests/link-vectors.json`, checked in CI.
Checked: the examples were recomputed with independent Python libraries (cobs, cryptography) and match; all existing
protocol fixtures and tests pass.
Left: implementations in the virtual deck, both apps and the firmware. Bluetooth data waits for risk test R1.

## 2026-12-17 — HID over USB and Bluetooth (branch `feat/phase-1-hid`)

Done: hotkeys, text (US layout) and media keys over USB (S3 boards) and Bluetooth (all boards); release of held keys
after any disconnect; pairing with a random 6-digit code on the screen (LE Secure Connections, D-037); link icons and a
"no computer connected" hint; a Cmd+Space button in the `-test` firmware.
Checked: CTest 45/45 with ASan and UBSan (report sequences, disconnect mid-press, invalid layouts, pairing screen on each
board), six firmware builds, screenshots by eye. USB, Bluetooth and pairing themselves have not run on a board.
Left: everything that needs a board, above all free heap on the ESP32-2424S012 (estimated 50-100 KB, R2). A text action
types at most about 127 characters, and only characters of a US keyboard.

## 2026-12-17 — Tile grid and storage (branch `feat/phase-1-layout-store`)

Done: deck core (layout upload, folders, toggles, live values, settings) that behaves like the virtual deck; layouts and
settings on LittleFS, safe against power loss; grid, ring, carousel and single-widget pages; fonts with German and
Ukrainian letters; default layout with Cmd+Space, media keys and a Volume folder; brightness and sleep; new partition
table for the ESP32-2424S012 with two 1.75 MB app slots.
Checked: CTest 35/35 with ASan and UBSan (power loss at every flash write step, corrupt files, scripted touches), six
firmware builds, screenshots by eye. Nothing was run on a board.
Left: key presses are only logged until HID is added. To check on the devices: LittleFS across a power cycle, free heap
on the C3, touch timing. The new C3 partition table needs a full erase before the first flash.

## 2026-12-17 — Display and touch (branch `feat/phase-1-display-touch`)

Done: esp_lcd drivers for the RGB (7B), QSPI ST77922 (ES3C35P) and SPI GC9A01 (2424S012) panels; GT911, ST77922 and
CST816 touch; 7B IO expander with a guard that keeps USB connected; backlight; all pins and timings generated from the
board profile; `-test` firmware per board with colour areas, edge outline and a touch marker.
Checked: six firmware builds, CTest 14/14 (driver logic, fixtures, screenshots). The ES3C35P init table equals its
source, all 63 commands. Nothing was run on a board.
Left: hardware gate on all three boards. ESP32-2424S012 firmware already fills 64 % of its app partition: BLE needs a
new partition table (R2). Tear sync on the ES3C35P (TE pin) is not used yet (R3).

## 2026-12-17 — Board profiles (branch `feat/phase-1-board-profiles`)

Done: pins, timings, bus settings and touch data for all three Tier 1 boards, each with sources and open doubts in
`notes`; `scripts/check-boards.py` (fields, pin conflicts, reserved pins) in CI.
Checked: pins compared with the vendor's own source files (7B, ES3C35P) and with a community board definition
(2424S012); the checker rejects an injected pin conflict. Nothing was tested on a board.
Left: to verify on the devices: 7B pixel clock (24 or 30 MHz), ES3C35P colour inversion and flash size, 2424S012 colour
order and touch chip.

## 2026-12-17 — Phase 0 foundation (branch `feat/phase-0-foundation`)

Done: protocol v0 with code generation for C, Swift, C# and TypeScript and 18 golden fixtures; firmware skeleton for the
three Tier 1 boards; LVGL simulator with screenshots; virtual DeckPult with scripted presses; macOS menu-bar and Windows
tray shells; editor scaffold; i18n check; CI workflow.
Checked locally on macOS: firmware builds for all three boards, CTest 7/7, Swift 9/9, C# 46/46, virtual deck 45/45,
editor 4/4 + build, generated code up to date, i18n. The simulator also passes in an Ubuntu container.
GitHub Actions: all 9 jobs pass.
Left:
- The Windows app was compiled, not started. The macOS menu-bar item was not checked by eye.
- No display or touch driver yet: firmware renders into a discarded buffer (pins need vendor sources, Phase 1 gate).
- ESP32-2424S012: 60 % of the default app partition is used before any BLE stack; it will need its own partition table (R2).
- Open before the protocol freeze (end of Phase 2): the web deck (D-090) runs every action on the host, but HID tiles
  send no `KeyEvent` today.
