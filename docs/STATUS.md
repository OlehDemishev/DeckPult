# Status

<!-- summary:start -->
**Stage:** Phase 1 (firmware base), step 3 of 4: tile grid and storage; display and touch wait for the on-device check
**Updated:** 2026-12-17

**Now:**
- Tile grid, layout and settings storage (`feat/phase-1-layout-store`, stacked on the display + touch PR)

**Next:**
- HID over USB (S3 boards) and BLE (all boards)

**Needs Oleh:**
- 🔧 Connect each board, flash its `-test` firmware and confirm "на экране ок" in https://github.com/OlehDemishev/DeckPult/pull/3
- Run the Windows tray app once on the Windows laptop
- Decide on .NET 8 (D-040): its support ended in November 2026
<!-- summary:end -->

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
