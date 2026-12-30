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

Host link (docs/LINK.md): the firmware's link code (`firmware/src/link/`: frames, Bluetooth pieces, sessions, link
manager) runs in the simulator unchanged. By default the USB data link is a fake port driven by scripts (below); the log is written to it
too, as on the ES3C35P and the ESP32-C3.
- `--pty` — a real serial link instead: opens a pseudo terminal, prints `pty: /dev/ttys…` on stdout and speaks the USB
  protocol on it (frames both ways, log lines ended by 0x00) in real time, with the SDL window or headless (not with
  `--screenshot`). Point a host app at that path. The macOS app only opens Espressif (VID 0x303A) ports, so it needs a
  way to open this path by hand. `tests/pty_check.py` plays the app against it.
- Bluetooth data goes through the firmware's `link_ble.c` as on the device: host envelopes are framed and written in
  pieces of ATT MTU - 3, the deck's frames come back as notification pieces of the same size (no radio, no NimBLE).
- Wi-Fi is not simulated (the Wi-Fi encryption has its own tests); scripts can drive a fake Wi-Fi link that carries
  plain envelopes.

Deck options:
- `--flash <dir>` — directory used as the board's flash (kept; layouts and settings survive a restart). Without it a
  temporary directory is used and removed at exit.
- `--layout <file.json>` — upload a layout as the host would (LayoutBegin, LayoutPage…, LayoutCommit). Format:
  `{"layoutId", "revision", "startPageId", "pages": [Page]}`, Page/Tile fields as in the proto in lowerCamelCase,
  enums by name (`"TILE_KIND_HID"`) or number; example `tests/layouts/showcase.json`.
- `--host <file.pb>` — send one encoded `Envelope` (e.g. `tests/protocol-fixtures/pb/*.pb`); repeatable.
- `--icon <i-….dpi>` — upload an icon file after `--layout` (IconChunks of 4 096 bytes; the id is the file name up to
  the first dot, as in `tests/icons/`); repeatable. Icons the layout does not use are deleted at the next commit or
  start, as on the device.
- `--geometry <out.json>` — headless: after `--layout`, write every page's tile rectangles, visible parts and status
  bar as JSON (format: `tests/ui-geometry/README.md`). `cmake --build build --target ui-geometry` rewrites
  `tests/ui-geometry/` from the layouts in `tests/geometry/`.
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
  Host link steps (`ble2`, `ble3`: the second and third Bluetooth connection, here and in `link`): `{"linkUp": "usb" | "ble" | "wifi"}`, `{"linkDown": …}` (Bluetooth: up = authenticated and
  subscribed to TX, down = unsubscribed or disconnected), `{"usb": {envelope}}` / `{"ble": …}` / `{"wifi": …}` (the
  app sends one envelope as JSON: `ping`, `pong`, `helloAck`, `wifiConfig` with `linkKey` in hex, or any deck message;
  `seq` optional, default the next one on that link; USB and Bluetooth go through the real frame encoder and decoder),
  `{"usbText": "…"}` / `{"usbHex": "…"}` (raw bytes on the port: log text, garbage, half frames), `{"bleHex": "…"}`
  (one raw piece written to RX), `{"bleMtu": 23}` (ATT MTU, default 185), `{"bleBusy": true | false | n}` (TX
  notifications find no buffer, any, or n more pieces), `{"bleReconnect": true}` (disconnect, reconnect and subscribe
  before the loop task looks), `{"clearSent": true}`, `{"iconUpload": {"file": "tests/icons/good/….dpi", "link": "usb",
  "chunk": 4096, "first": 0, "count": n, "id": "…"}}` (IconChunks on a link, each followed by a Ping, as the app sends
  them; paths relative to the repository; `id` defaults to the file name). Envelopes can be `iconChunk` (`data` in
  base64), `layoutPageRequest`, `iconRequest`.
  Expectations: `sent` (what the deck sent since the last clear, one line each: `usb hello dp-02000000514d transport 1`,
  `wifi key_event main/k6 1`, `usb pong 42`, `usb wifi_status 1`, `usb error 1 re 2`, `usb layout_state icons 3 4 missing
  i-…`, `ble layout_page 7/3 ring`, `usb icon_chunk i-… 0+4096/7436`), `icons` (ids stored on flash, sorted), `ready` (READY links, e.g.
  `["usb", "wifi"]`), `usbClean` (everything the deck wrote on the fake port decoded: frames and log lines never
  interleaved). The simulator's `device_id` is `dp-02000000514d`.
  A failed expectation prints `FAIL …` and the exit code is 1. Examples in `tests/scripts/`.

Sink calls go to stdout (`hid <page>/<key>: hotkey(mods=0x08 keys=0x2c)`, `report usb kb 08 2c`, `key_event <page>/<key> DOWN`,
`backlight 60%`, `error <code>: …` for a rejected host message); the firmware log goes to stderr (`log: …`).

The default layout's labels come from `i18n/en.json`. To try another catalog, configure with
`-DDECKPULT_I18N_DIR=<dir>` (also read from the environment variable of that name).

## Tests (CTest)
Host link (all ASan + UBSan; the crypto is mbedTLS 3.6.7, the version in the pinned Arduino core, fetched by CMake and
checked by SHA-256; Apache-2.0, GPL-3.0-compatible):
- `link_frame` — golden frames from `tests/link-vectors.json`, the same stream cut into chunks of every size, garbage,
  log text and truncated frames between frames, bit flips, random noise, the size limit checked before allocating (a
  watching allocator), out of memory, frames kept by the receiver; the streaming frame writer gives the bytes of
  `link_frame_encode` for zero runs, runs around 254 bytes and random envelopes up to 33 024 bytes, in any piece size.
- `link_channel` — golden keys and packets both ways from `tests/link-vectors.json`; bad host hello, tampering,
  reordering, replay, the size limit before authentication, bad device ids.
- `link_manager` — sessions and the link manager with the real deck core: USB opening (no Hello unasked, seq ≠ 1
  ignored, Ping seq 1 → Hello), rule 2 with `in_reply_to`, protocol mismatch, the 15 s timeout (decodable envelopes
  count, undecodable bytes do not), sessions one after another, failover USB ↔ Wi-Fi, key events during failover sent
  once, an upload interrupted by link loss (and surviving loss of the other link), WifiConfig over Wi-Fi refused and a
  bad key refused, two hosts, that the password and the key never reach the log; docs/EDITOR.md answers: LayoutState
  after HelloAck (best link only, after WifiStatus), after a commit and after the last icon chunk (before the next
  Pong), on the next best link when the best one is lost or times out; a 30 KB LayoutPage and IconChunk read-back on
  USB (framed by the streaming writer in pieces of 1 to 97 bytes) and Wi-Fi; errors with `in_reply_to`; an icon
  upload dropped with its link and sent again on another.
- `link_ble` — Bluetooth pieces (`firmware/src/link/link_ble.c`): random RX piece sizes across frames at MTU 23, 247
  and 256 (a maximum and an empty envelope included); TX pieces of exactly MTU - 3 at most, never across a frame, with
  a stack that is busy every third time (retried, nothing lost or doubled); one lost piece = exactly one lost frame
  (every piece tried); a refused piece costs its frame only; full TX ring (whole frames or nothing), full inbox and a
  full receive budget (memory always returned, checked by a counting allocator); reconnects in the middle of a frame
  both ways, fast reconnects (old envelopes dropped, down before up, TX emptied), a reconnect while loop() hands out
  envelopes; both sides on two threads; the link manager on top: Bluetooth opening (seq ≠ 1 ignored, Ping seq 1 →
  Hello with transport BLE, HelloAck → WifiStatus), WifiConfig over Bluetooth accepted (bad key refused), failover
  USB → Bluetooth → Wi-Fi with key events once, an upload lost on a fast reconnect; large envelopes
  (`link_ble_send_owned`) in order among small ones at MTU 23, 185 and 247 with a busy stack, a failed piece costing
  that envelope only, the limits (4 waiting, 33 024 bytes, not connected) and a disconnect while one is being sent.
- `wifi_logic` — back-off, disconnect reasons, wrong password after two handshake failures, host search retries,
  WifiConfig checks.
- `script_computers_ble_*` — the same with three computers on Bluetooth alone; a newcomer in a lower slot does not take over.
- `script_computers_*` — two computers at once: a tap on the pages panel moves key events and keyboard reports to the other
  one, and back when it goes.
- `script_link_sessions` — the same link code inside the simulator, driven by a script; `script_link_ble` — Bluetooth
  in the simulator: opening at MTU 23, a broken piece, a busy stack, WifiConfig, failover USB → Bluetooth → Wi-Fi, a
  fast reconnect, the 15 s timeout, a LayoutPage answer at MTU 23 and two errors; `pty_session` — `--pty` with
  `tests/pty_check.py` as the app (Ping seq 1 → Hello, HelloAck → WifiStatus, Ping → Pong, log lines ended by 0x00).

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
- `deck_icons` — uploaded icons with every file in `tests/icons/` (good ones in chunks of 4 096, 1 000, 7 and 1 bytes,
  stored and read back byte for byte; bad ones refused with `BAD_ICON_CHUNK` and nothing left on flash), chunk rules
  (ids, sizes, a 4 GB total, gaps, another total, restarts, another icon in between, content that does not fit the
  id), the upload dropped by link loss and by a restart, LayoutState (order, duplicates, toggle icons, built-in and
  other ids, a corrupt icon file), deletion of unused icons at commit and boot, power loss at every flash step of an
  upload and of a commit that deletes icons, a full flash (`STORAGE_FULL` for an icon and for a page), page read-back
  (stored bytes, default layout, `BAD_LAYOUT` before `UNKNOWN_PAGE`). ASan + UBSan.
- `script_icons_<board>` — on the three Tier 1 boards: `tests/layouts/icons.json` with three icons given by `--icon`,
  a missing one shown as its label, two more uploaded over USB with a Ping after each chunk, a TileUpdate to an
  uploaded icon; grid, ring, carousel and single-widget pages (screenshots `icons-<board>-*.png`).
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
- `geometry_<case>_<board>` + `geometry_current_<case>_<board>` — every layout in `tests/geometry/` on every board
  through `--geometry`, compared byte for byte with `tests/ui-geometry/` (the editor's preview tests use those files).
- `script_*` — scripted taps: default layout (Search sends 0x2C + GUI, folder and back, mute), carousel drag sends no
  press, sleep (first touch only wakes), ring pages, the protocol fixtures uploaded with `--host`, and
  `flash_persist_*` (a layout written to `--flash` is active after a restart).
