# Status

<!-- summary:start -->
**Stage:** Phase 1 (firmware base), step 1 of 4: board profiles
**Updated:** 2026-12-17

**Now:**
- Board profiles with sourced pins (`feat/phase-1-board-profiles`, stacked on the Phase 0 PR)

**Next:**
- Display + touch drivers for the three Tier 1 boards
- Tile grid from a stored layout, settings storage
- HID over USB (S3 boards) and BLE (all boards)
- On-device check of everything above

**Needs Oleh:**
- Merge the Phase 0 PR: https://github.com/OlehDemishev/DeckPult/pull/1, then the board profiles PR
- Later in Phase 1: connect each board and confirm "на экране ок"
- Run the Windows tray app once on the Windows laptop
- Decide on .NET 8 (D-040): its support ended in November 2026
<!-- summary:end -->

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
