# Status

<!-- summary:start -->
**Stage:** Phase 0 (foundation) built and passing locally; CI has not run yet
**Updated:** 2026-12-17

**Now:**
- Phase 0 on branch `feat/phase-0-foundation`

**Next:**
- Publish the repository, open the PR, get CI green
- Phase 1: board pins from vendor sources, display + touch on the three Tier 1 boards, USB/BLE HID

**Needs Oleh:**
- Go-ahead to create the public GitHub repository and push; merge of the Phase 0 PR
- Run the Windows tray app once on the Windows laptop
- Decide on .NET 8 (D-040): its support ended in November 2026
<!-- summary:end -->

## 2026-12-17 — Phase 0 foundation (branch `feat/phase-0-foundation`)

Done: protocol v0 with code generation for C, Swift, C# and TypeScript and 18 golden fixtures; firmware skeleton for the
three Tier 1 boards; LVGL simulator with screenshots; virtual DeckPult with scripted presses; macOS menu-bar and Windows
tray shells; editor scaffold; i18n check; CI workflow.
Checked locally on macOS: firmware builds for all three boards, CTest 7/7, Swift 9/9, C# 46/46, virtual deck 45/45,
editor 4/4 + build, generated code up to date, i18n. The simulator also passes in an Ubuntu container.
Left:
- CI has never run. The Windows app was compiled, not started. The macOS menu-bar item was not checked by eye.
- No display or touch driver yet: firmware renders into a discarded buffer (pins need vendor sources, Phase 1 gate).
- ESP32-2424S012: 60 % of the default app partition is used before any BLE stack; it will need its own partition table (R2).
- Open before the protocol freeze (end of Phase 2): the web deck (D-090) runs every action on the host, but HID tiles
  send no `KeyEvent` today.
