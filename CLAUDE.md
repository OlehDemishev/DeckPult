# DeckPult — instructions for AI agents

DeckPult is an open-source (GPL-3.0) Stream Deck–style controller that runs on ESP32 boards with a touch screen.
v1 first reproduces the feature set of the Ulanzi D200X (without its USB-C dock), then goes beyond it
(large widgets, Claude Code integration, multiple devices, smart home).

Read before any work: `docs/SPEC.md` (scope + phases), `docs/ARCHITECTURE.md`, `docs/DECISIONS.md`, `docs/BOARDS.md`.
Decisions in `docs/DECISIONS.md` are settled. Do not reopen them in code; propose a new decision in a PR instead.

## Repository map

| Path | What | Owner |
|---|---|---|
| `proto/` | `deckpult.proto` — the single protocol definition for device ⇄ host | Fable (review), all |
| `firmware/` | ESP32 firmware: PlatformIO + Arduino (core 3.x) + LVGL + esp_lcd | Opus |
| `boards/` | Board profiles (JSON): chip, bus, display/touch driver, resolution, shape, pins, capabilities | Opus |
| `app-macos/` | Native macOS shell (Swift): menu bar, USB/BLE/Wi-Fi link, actions, permissions, WKWebView editor | Opus |
| `app-windows/` | Native Windows shell (.NET 8 + WPF): tray, USB/BLE/Wi-Fi link, actions, WebView2 editor | Opus |
| `editor/` | Shared configuration editor (Svelte + TypeScript), runs inside both native shells | Gemini |
| `web-flasher/` | Web page that installs DeckPult on a new board from the browser (Svelte + esptool-js) | Opus |
| `deck-web/` | Web deck (PWA) for iPad / tablets / phones — virtual DeckPult with a UI, Phase 3b | Gemini |
| `app-ios/` | Native deck app for iPhone and iPad (SwiftUI), D-092 | Opus |
| `plugin-host/` | Shared JS runtime that runs first-party plugins; plugins talk to the host app over local WebSocket | Gemini |
| `plugins/` | First-party plugins (TypeScript) | Gemini |
| `presets/` | Bundled presets (layouts) + gallery format | Gemini |
| `i18n/` | UI string catalogs. Source language: English | Gemini |
| `simulator/` | LVGL firmware UI running on the Mac as a desktop window (for screenshots/tests without hardware) | Opus |
| `tools/virtual-deck/` | Virtual DeckPult: speaks the real protocol over WebSocket so hosts/plugins can be tested without a board | Opus |
| `tests/protocol-fixtures/` | Golden protocol messages that the C++, Swift and C# implementations must all encode/decode identically | all |

## Team and workflow

- **Fable** — orchestrator and reviewer. Splits phases into tasks, assigns, reviews, merges.
- **Opus** — firmware, BLE/USB/Wi-Fi transports, board profiles, Swift app, C# app, simulator, virtual deck.
- **Gemini** — Svelte editor, web deck (PWA), plugin host, plugins, presets, translations.
- **Oleh (human)** — owner. Only he can pass hardware gates.

All work runs locally (Mac Mini + MacBook Air over SSH; Windows laptop over OpenSSH for Windows tests). No cloud runners
except GitHub Actions CI.

## Golden rules

1. **One protocol.** `proto/deckpult.proto` is the only definition. Any change regenerates nanopb (C), swift-protobuf and
   Google.Protobuf (C#) code **and** updates `tests/protocol-fixtures/` in the same PR. Breaking change ⇒ bump
   `PROTOCOL_VERSION`. After Phase 2 the protocol is frozen: changes need Fable's explicit approval.
2. **Never invent pins or init sequences.** Every value in a board profile must come from the vendor schematic, wiki or
   official example. Put the source URL in the profile's `sources` field. Unknown ⇒ leave `TODO`, do not guess.
3. **Hardware checks do not hold a merge** (Oleh, 2026-12-30). For tasks marked 🔧 in `docs/SPEC.md` the agent flashes and checks a
   connected board itself, with a backup of the board first. What only a person can judge goes on one list in `docs/STATUS.md`; merge without waiting.
4. **Hardware last, not first.** Prove it in the simulator / virtual deck / fixtures first, then check on a connected board.
   Do not ask him to test something that a tool could have tested.
5. **Graceful capability degradation.** Firmware reads capabilities from the board profile. A board without USB OTG
   (ESP32-C3/C6/classic) gets HID over BLE only; the apps must show "USB HID not available on this board" — never fail.
6. **Security.** The device never sends shell commands. For host actions it sends only IDs (slot + key/action ID); the
   command itself lives on the computer. Shell/script actions run only after the user approved them on that computer
   (allowlist by hash). BLE pairing requires the 6-digit code shown on the device screen.
7. **Strings.** No hard-coded UI text. English is the source; DE and UK ship in v1. **Never add Russian** — DeckPult is a
   free product (owner's language policy).
8. **License.** GPL-3.0. Every dependency must be GPL-3.0-compatible. Note new dependencies in the PR description.
9. **Small PRs.** One task = one PR, with tests. CI must be green. Describe what was tested on what (simulator / virtual
   deck / which board).

## Definition of done (every task)

- Builds for all affected targets (all three Tier 1 board envs for firmware changes).
- Tests added/updated; protocol fixtures pass in C++, Swift and C# if the protocol was touched.
- No new hard-coded strings; i18n keys added in `i18n/en.json` (+ DE/UK or marked for translation).
- Docs updated if behaviour, protocol or board support changed.
- If the task is marked 🔧: checked on a connected board by the agent, or put on the list of hand checks in `docs/STATUS.md`.

## Build commands

Run from the repository root; details and prerequisites are in each folder's README.

| Part | Command |
|---|---|
| Protocol (C, Swift, C#, fixtures) | `scripts/gen-proto.sh`, then `npm run gen` in `tools/virtual-deck`; `--check` / `gen:check` verify |
| Translations | `python3 scripts/check-i18n.py` |
| Board profiles | `python3 scripts/check-boards.py` |
| Firmware | `pio run -d firmware` (all boards) or `-e waveshare-7b` / `es3c35p` / `esp32-2424s012` |
| Simulator + C++ tests | `cmake -S simulator -B simulator/build -G Ninja && cmake --build simulator/build && ctest --test-dir simulator/build` |
| macOS app | `swift test --package-path app-macos` |
| iPhone and iPad app | `swift test --package-path app-ios`; `scripts/gen-ios-project.sh`, then Xcode or `xcodebuild` (app-ios/README.md) |
| Windows app | `dotnet test app-windows/DeckPult.sln` (needs Microsoft's .NET 8 SDK; Homebrew's cannot build WPF) |
| Virtual deck | `npm ci && npm run gen:check && npm run typecheck && npm test` in `tools/virtual-deck` |
| Plugin host + plugins | `npm ci && npm run typecheck && npm test` in `plugin-host` (builds too; the macOS end-to-end test needs the build) |
| Editor | `npm ci && npm run check && npm test && npm run build` in `editor` |
| Web flasher | `npm ci && npm run check && npm test && npm run build` in `web-flasher`; whole site: `scripts/build-web-flasher.sh` |
| Web deck | the same in `deck-web`, after `npm ci` in `tools/virtual-deck` and `editor` |
