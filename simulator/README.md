# simulator/
The firmware's deck (`firmware/src/deck/`), HID engine (`firmware/src/hid/`) and UI (`firmware/src/ui/`), same sources and same
`firmware/include/lv_conf.h`, built for the desktop, plus the C/C++ tests. Renders any board profile's resolution and shape; round screens get a circular mask. Owner: Opus.

LVGL and nlohmann/json are downloaded by CMake FetchContent into the build directory. The LVGL version
(`DECKPULT_LVGL_VERSION` in `CMakeLists.txt`) must match `lib_deps` in `firmware/platformio.ini`; configure fails if they differ.

## Requirements
- CMake ≥ 3.20, a C/C++17 compiler, Ninja (optional).
- SDL2 for the window mode only: macOS `brew install sdl2-compat`; Ubuntu `apt install libsdl2-dev`.
  Without SDL configure with `-DDECKPULT_SIM_SDL=OFF`; `--screenshot` and all tests still work.

## Commands
```sh
cd simulator
cmake -S . -B build -G Ninja                      # add -DDECKPULT_SIM_SDL=OFF for a headless build
cmake --build build
ctest --test-dir build --output-on-failure

./build/deckpult-sim --board waveshare-esp32-s3-touch-lcd-7b          # SDL window, close it to quit
./build/deckpult-sim --board esp32-2424s012 --screenshot round.png    # headless PNG, then exit
./build/deckpult-sim --board lcdwiki-es3c35p --test-screen             # hardware test screen; the mouse is the finger
```
`--board` takes a profile id (`boards/<id>.json`); `--boards-dir <dir>` reads profiles from elsewhere.
`--connect usb|ble` (repeatable) starts with a computer on that fake link; `usb` fails on a board without
`capabilities.usb_hid`.

Deck options:
- `--flash <dir>` — directory used as the board's flash (kept; layouts and settings survive a restart). Without it a
  temporary directory is used and removed at exit.
- `--layout <file.json>` — upload a layout as the host would (LayoutBegin, LayoutPage…, LayoutCommit). Format:
  `{"layoutId", "revision", "startPageId", "pages": [Page]}`, Page/Tile fields as in the proto in lowerCamelCase,
  enums by name (`"TILE_KIND_HID"`) or number; example `tests/layouts/showcase.json`.
- `--host <file.pb>` — send one encoded `Envelope` (e.g. `tests/protocol-fixtures/pb/*.pb`); repeatable.
- `--script <file.json>` — a list of steps, run headless on a virtual clock: `{"tap": "<keyId>" | [x, y]}`,
  `{"long": …}` (800 ms), `{"down": …}` … `{"up": true}` (hold across other steps), `{"drag": {"from": "<keyId>" | [x, y], "by": [dx, dy]}}`, `{"wait": ms}`,
  `{"host": {"tileUpdate": {…}}}` (any host message as JSON), `{"screenshot": "<name>"}` (next to the main PNG as
  `<png>-<name>.png`), `{"expect": {"page", "layout", "hid", "keyEvents", "lastHid", "sleeping", "backlight",
  "reports", "link", "idle", "hint", "pairing"}}`.
  Links: `{"link": {"usb": true, "ble": false, "usbAsleep": true}}` (a computer connects / disconnects / suspends USB), `{"pairing": 482915}` (the BLE
  stack asks to show a code), `{"pairingEnd": true | false}` (paired / failed), `{"busy": {"usb": true | false | n}}`
  (the link refuses reports, takes any, or takes n more), `{"clearReports": true}`. `reports` lists every report since
  the last clear as `usb kb 08 2c` (link, keyboard, modifiers, keys) or `ble cc 00e2` (consumer usage); `link` is
  `USB`, `BLE` or `none`; `idle` = nothing queued or owed; `hint` = "No computer connected" is up. With
  `--test-screen`, `"testButton"` is a tap target (the Send Cmd+Space button).
  A failed expectation prints `FAIL …` and the exit code is 1. Examples in `tests/scripts/`.

Sink calls go to stdout (`hid <page>/<key>: hotkey(mods=0x08 keys=0x2c)`, `report usb kb 08 2c`, `key_event <page>/<key> DOWN`,
`backlight 60%`, `error <code>: …` for a rejected host message); the firmware log goes to stderr (`log: …`).

The default layout's labels come from `i18n/en.json`. To try another catalog, configure with
`-DDECKPULT_I18N_DIR=<dir>` (also read from the environment variable of that name).

## Tests (CTest)
- `protocol_fixtures` — decodes every `tests/protocol-fixtures/pb/*.pb` with nanopb (`PB_ENABLE_MALLOC`), re-encodes,
  requires identical bytes, then `pb_release`. Fails if no fixtures are found. Built with ASan + UBSan
  (`-DDECKPULT_SANITIZE=OFF` to disable); on Linux LeakSanitizer also checks that `pb_release` frees everything.
- `hw_logic` — unit tests for `firmware/src/hw/hw_logic.c`: GT911, CST816 and ST77922 touch records, touch coordinate
  mapping (swap/mirror/clamp), 4-pixel alignment of partial updates, backlight values (LEDC duty, inverted expander PWM
  with the vendor's clamp at 97) and the IO expander guard that keeps the USB/CAN select bit low. ASan + UBSan.
- `test_screen_<board>` + `test_screen_check_<board>` — renders the hardware test screen (`--test-screen`, touch marker
  placed near the bottom) and checks pure red, green and blue areas and the white outline on the outermost pixels.
- `screenshot_<board>` + `screenshot_check_<board>` — for every `boards/*.json`: render the default layout headless,
  then check the PNG size matches the profile, the image is not blank, and round screens have masked corners. PNGs
  land in `build/screenshots/`.
- `deck_core` — the deck core against a temp directory, mirroring `tools/virtual-deck/test/session.test.ts` (upload
  rules and error codes, folders and back, toggles, TileUpdate, ActivePage, settings merge, presses) plus device
  cases: default layout per screen, layout survives a restart, the protocol fixtures as envelopes. ASan + UBSan.
- `deck_store` — flash storage with a fault-injecting file system: power loss at every write / rename / remove of an
  upload and of a settings save, then a restart must show the old or the new state and leave no stray files; write
  failures without restart; corrupt, truncated and missing files fall back to defaults. ASan + UBSan.
- `showcase_<board>` — `tests/layouts/showcase.json` (Ukrainian and German labels, 2×1 and 2×2 tiles, toggles on,
  progress, light colours) plus its carousel, single-widget and ring pages.
- `hid_engine` — the HID engine against fake links: report sequences and timing (hotkeys, text, media keys, delays,
  clamped delays), the US layout table, invalid layout data (more than 6 keys, unknown modifier bits, out-of-range
  usages, one bad action drops the press), full queue and ring wrap-around, link choice, stuck-key safety (link lost
  mid-press, USB taking over from BLE, cancel, a link that stops taking reports). ASan + UBSan.
- `script_pairing_<board>` — the pairing code over the page on every board: wakes a sleeping screen and keeps it
  awake, swallows taps, leading zeros, success, failure hint. `script_test_screen_hotkey_<board>` — the test screen's
  Send Cmd+Space button with and without a link. `script_hid_links_usb` / `_ble` — `tests/layouts/hid.json` through the
  links: USB before BLE, the no-computer hint, typed text, a dropped invalid press, a delay, a link lost mid-press.
  `script_no_usb_on_c3` — a USB link on the C3 must fail.
- `script_*` — scripted taps: default layout (Search sends 0x2C + GUI, folder and back, mute), carousel drag sends no
  press, sleep (first touch only wakes), ring pages, the protocol fixtures uploaded with `--host`, and
  `flash_persist_*` (a layout written to `--flash` is active after a restart).
