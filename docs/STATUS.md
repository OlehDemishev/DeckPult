# Status

<!-- summary:start -->
**Stage:** Phase 2 (link + shells) started with everything that needs no board; Phase 1 code waits for the on-device check
**Updated:** 2026-12-17

**Now:**
- Phase 2 code is written without a board: USB, Bluetooth and Wi-Fi links in the firmware and in both apps (pull/6 to pull/11
  and the Bluetooth branches)
- Waiting for boards: pull/3 (display + touch), pull/4 (tile grid), pull/5 (HID); everything after them is stacked on these

**Next:**
- On-device check of the three boards, fixes from it
- Risk test R1 on a board (keys and app data on one Bluetooth connection; steps in `firmware/README.md`), then merge Phase 2
  and freeze the protocol

**Needs Oleh:**
- 🔧 Connect each board, flash its `-test` firmware from `feat/phase-1-hid` (it checks display, touch and keys at once) and confirm
  "на экране ок" in pull/3, pull/4 and pull/5
- Run the Windows tray app once on the Windows laptop
- Decide on .NET 8 (D-040): its support ended in November 2026
- Before release: request an own USB product ID from Espressif (github.com/espressif/usb-pids)
<!-- summary:end -->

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
