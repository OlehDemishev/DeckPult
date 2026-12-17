# firmware/
PlatformIO + Arduino core 3.x (pioarduino) + LVGL. Owner: Opus.

## Layout
- `platformio.ini` — one env per Tier 1 board plus a `*-test` env per board (hardware test screen); platform and LVGL
  are pinned.
- `scripts/board_profile.py` — pre-build script: reads `boards/<custom_board_profile>.json` and generates
  `deckpult_board.h` in the env's build directory: `DECKPULT_*` macros (screen, which display / touch / backlight /
  expander driver) and C++ constants in `deckpult::board` (every pin, bus setting and timing). A missing value, a
  `"TODO"`, an unknown driver or a chip that does not match the env stops the build with the profile path and field.
  It also sets the source filter so only this board's drivers are compiled, defines `DECK_UI_ONLY_<CLASS>` (the UI and
  fonts of the board's screen class only) and runs `scripts/gen_strings.py`.
- `scripts/gen_strings.py` — generates `deck_strings.h` (labels of the default layout, pairing screen and hint texts)
  from `i18n/en.json`. A missing
  key stops the build with its name. `DECKPULT_I18N_DIR=<dir>` builds against another catalog.
- `scripts/gen-fonts.sh` — regenerates `src/ui/fonts/` (see `src/ui/fonts/README.md`, licences there).
- `partitions/esp32-2424s012.csv` — the C3's 4 MB table (below). The S3 boards use the core's `default_16MB.csv`.
- `include/lv_conf.h` — LVGL config, shared with `simulator/`.
- `src/deck/` — the deck, plain C (no Arduino, no LVGL), compiled and tested by the simulator too:
  - `deck_core.c` — layout upload (LayoutBegin/Page/Commit with the proto's rules and error codes), current page,
    folders and back, toggle state, live TileUpdate values, ActivePage, settings merge, presses. Side effects go
    through sinks: run HID actions, send a KeyEvent, "something changed" for the UI;
  - `deck_store.c` — layout and settings on flash through `deck_fs.h` (`deck_fs_posix.c`: stdio/POSIX, LittleFS on the
    device, a directory on the desktop);
  - `deck_default.c` — the first-boot layout per screen class and the default settings.
- `src/hid/` — keyboard output, plain C, compiled and tested by the simulator too:
  - `hid_engine.c` — turns a key's HID actions and delays into timed keyboard / consumer reports for the chosen link
    (below); `hid_descriptor.h` — the report descriptor and report bytes shared by USB and BLE;
  - `hid_link.c` — glue on the loop task: link events → engine + status icons + pairing screen, the deck's HID sink,
    the "no computer connected" hint.
- `src/ui/` — the UI, plain LVGL (no Arduino), compiled by the simulator too: `deck_ui.c` (tile grid, ring, carousel,
  single widget, sleep), `test_screen.c` (hardware test screen), `link_ui.c` (USB / Bluetooth / Wi-Fi status icons,
  pairing code screen, hint), `fonts/` (generated, with DE and UK letters).
- `src/hw/` — the hardware layer (`hw.h` is its interface):
  - `display_rgb.cpp` (RGB panels: two PSRAM frame buffers, LVGL direct mode, bounce buffer, tear-free buffer swap) and
    `display_spi.cpp` (SPI / QSPI panels: two small DMA draw buffers in internal RAM, LVGL partial mode);
  - `touch.cpp` (LVGL pointer, coordinate mapping) + `touch_gt911.cpp`, `touch_cst816s.cpp`, `touch_st77922.cpp`;
  - `backlight_ledc.cpp`, `backlight_expander.cpp`, `expander_waveshare_mcu.cpp`, `i2c_bus.cpp`, `log.cpp`;
  - `panel_init_st77922_es3c35p.c` — the ES3C35P panel's init table (MIT, from xiaozhi-esp32; see the file header);
  - `hw_logic.c` — pure logic (touch records, mapping, backlight values, expander guard), unit-tested in `simulator/`;
  - `links.cpp` — the queue that carries USB / BLE events from their tasks to the loop task, and the report dispatch;
    `usb_hid.cpp` (S3 boards with `capabilities.usb_hid`) and `ble_hid.c` (`capabilities.ble`) — see "Keyboard output".
- `src/vendor/` — Espressif esp_lcd panel drivers, copied unmodified (licence and `idf_component.yml` with version and
  commit next to each): `esp_lcd_gc9a01` 2.0.4, `esp_lcd_st77922` 2.1.1, both Apache-2.0. Vendored rather than pulled
  by the component manager, which needs a full ESP-IDF rebuild under pioarduino.
- `src/proto/` — generated nanopb code + vendored nanopb 0.4.9.3 runtime. Do not edit; regenerate with
  `scripts/gen-proto.sh`. Built with `PB_ENABLE_MALLOC` (pages, tiles, icon data are `FT_POINTER`).
- `src/main.cpp` — boot, USB, display, touch, LVGL, LittleFS + deck + UI (or the test screen), backlight on after the
  first frame, then Bluetooth. The loop task runs link events, the HID engine and LVGL. KeyEvents only log (no data
  link yet).

| Env | Board profile | Display | Touch |
|---|---|---|---|
| `waveshare-7b` | `waveshare-esp32-s3-touch-lcd-7b` | RGB 1024×600 | GT911 (reset via IO expander) |
| `es3c35p` | `lcdwiki-es3c35p` | QSPI ST77922 320×480 | ST77922 built-in, I2C 0x55 |
| `esp32-2424s012` | `esp32-2424s012` | SPI GC9A01 240×240 round | CST816S/D |

Each env has a `-test` twin (`waveshare-7b-test`, …) that shows the hardware test screen instead of the deck.

## Deck: layout, storage, settings
- **Memory.** Only the current page is decoded in RAM (nanopb, `PB_ENABLE_MALLOC`); a TileUpdate for another page
  decodes that page briefly. Uploaded pages go straight to flash, same code on every board. Limits: 32 pages,
  32 KB per encoded page, 64 tiles with live values.
- **Files** (LittleFS, partition label `spiffs`, directory `/littlefs/deck`): `l<gen>/p<i>` one encoded `Page` per
  file, `layout` the manifest (layout id, revision, start page, page ids), `settings` an encoded `SettingsUpdate`.
  Every file ends with a CRC-32. Pages go into the new generation's directory; the manifest and the settings are
  written as `*.tmp` and renamed. A layout becomes active only when its manifest is renamed into place, so power loss leaves either the old or the new layout. At boot, files of an
  interrupted upload are removed; a corrupt manifest, page or settings file is logged (`store: …`), removed,
  and the default layout / settings are used. Unchanged settings are not rewritten. If LittleFS cannot be mounted it
  is formatted; if that fails too the deck runs on the default layout and uploads fail with an error.
- **Default layout** (no layout on flash): Search (Cmd+Space: usage 0x2C + GUI), previous / play-pause / next, and a
  Volume folder with volume down, mute, volume up and Back. Labels come from `i18n/en.json` at build time.
- **Settings**: brightness (backlight) and `sleep_after_s` (screen off; the first touch only wakes it) are applied;
  screensaver, host switch mode and language are stored only. Defaults: 100 %, never sleep, screensaver off, host
  switch "tile", language "en".
- **Presses**: HID tiles and HID toggles act on touch-down, folders on release, host tiles send KeyEvent
  DOWN / LONG / UP. In a carousel a press counts only after the finger lifts without swiping.

### Partitions
| Board | Table | App slots | LittleFS | Core dump |
|---|---|---|---|---|
| ES3C35P, 7B (16 MB) | `default_16MB.csv` (Arduino core) | 2 × 6.25 MB | 3.375 MB at 0xC90000 | 64 KB |
| ESP32-2424S012 (4 MB) | `partitions/esp32-2424s012.csv` | 2 × 1.75 MB (0x10000, 0x1D0000) | 384 KB at 0x390000 | 64 KB at 0x3F0000 |

The C3 table ends exactly at 4 MB, app offsets are 64 KB aligned; `gen_esp32part.py` (run by the build) verifies it.
Core dumps go to flash on both chips (`CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH` in the core's sdkconfig), so both tables
need the `coredump` partition. Changing a table needs a full flash (`pio run -t erase`, then upload): the old LittleFS
contents are lost.

## Behaviour on errors
Nothing reboots on a hardware error. Each failed step is logged with what failed and the ESP-IDF error name, e.g.
`touch: init failed: ESP_ERR_INVALID_STATE` after `GT911: read product id at I2C 0x5D failed: …`. If touch fails, the
display still works (the test screen shows ⚠ instead of coordinates). If the display fails, the firmware stays up
and only logs. The CST816 sleeps when idle and does not answer on I2C; that is treated as "no touch" and not logged.

## Commands
PlatformIO Core 6.x (`pip install platformio`, or `~/.local/bin/pio` here). The first build downloads the platform and
toolchains into `~/.platformio` (several GB).

```sh
cd firmware
pio run                                  # build all six envs
DECKPULT_I18N_DIR=/path/to/i18n pio run  # build against another i18n catalog (default: ../i18n)
pio run -e es3c35p                       # one env
pio run -e es3c35p-test -t upload        # flash the test screen
pio device monitor                       # serial log, 115200 baud
```

Build output goes to `firmware/.pio/` (gitignored).

## Flashing and the serial log, per board

### Waveshare ESP32-S3-Touch-LCD-7B
- **Cable:** the USB-C connector of the CH343 USB-to-UART chip (marked **UART1** per the board profile's notes; the
  vendor wiki calls it "USB TO UART"). Use it for flashing *and* for the log.
  The other connector (marked USB) is the ESP32-S3's native USB: the deck's USB keyboard (no serial port there).
- **Flashing:** `pio run -e waveshare-7b-test -t upload`. The board's auto-reset circuit normally puts it into download
  mode by itself. If the upload cannot connect: hold **BOOT**, press and release **RESET**, release BOOT, upload again,
  then press RESET to start the firmware.
- **Log:** `pio device monitor` on the same port. The log uses UART0, the same UART the upload uses, so if uploading
  works the log is there too. If the port shows up but even uploading cannot connect, check the board's UART selection
  switch (UART1 / UART2): the vendor wiki says it selects which UART the connector is wired to.

### LCDWIKI ES3C35P
- **Cable:** the only USB-C connector (native USB of the ESP32-S3, no serial chip).
- **Flashing:** `pio run -e es3c35p-test -t upload`. While DeckPult firmware runs, the upload resets the board into
  download mode over USB by itself. For the very first flash (other firmware on the board), or if the upload cannot
  find or open the port: hold **BOOT**, press and release **RESET** (or plug the cable in while holding BOOT), release
  BOOT, upload, then press RESET.
- **Log:** the firmware's own USB serial port (TinyUSB CDC; the board is a CDC + HID keyboard composite device). It
  appears a second or two after reset and may have a different name than the port used for flashing; pick it with
  `pio device monitor -p <port>` if asked. Lines printed
  before the monitor opened the port are replayed between `--- boot log ---` markers when it connects. Messages from
  the first ~1 s of boot (bootloader) go to UART0 pins that are not on a connector and cannot be seen.

### ESP32-2424S012 (C variant, with touch)
- **Cable:** the USB-C connector is the ESP32-C3's native USB Serial/JTAG (no serial chip). It has no CC resistors, so
  use a **USB-A to USB-C** cable; a USB-C to USB-C cable may give no power at all.
- **Flashing:** `pio run -e esp32-2424s012-test -t upload`; reset into download mode is automatic. If the port is
  missing or the upload fails (for example a crashing firmware): hold **BOOT**, press and release **RST**, release
  BOOT, upload, press RST.
- **Log:** `pio device monitor` on the same port. As on the ES3C35P, the boot log is replayed when the monitor connects.

### Why these USB settings (`platformio.ini`)
- 7B: `ARDUINO_USB_MODE=0` (TinyUSB, needed for USB HID on the native port), `ARDUINO_USB_CDC_ON_BOOT=0`: `Serial` is
  UART0, which goes to the CH343 connector.
- ES3C35P: `ARDUINO_USB_MODE=0`, `ARDUINO_USB_CDC_ON_BOOT=0`, `DECKPULT_LOG_USB_CDC=1`: the log goes to a TinyUSB CDC
  port (`LogSerial` in `usb_hid.cpp`) on the native connector, next to the HID keyboard. CDC-on-boot is off because
  with it the core starts USB before `setup()`, and the configuration descriptor (remote wakeup) can no longer be set.
- ESP32-2424S012: `ARDUINO_USB_MODE=1`, `ARDUINO_USB_CDC_ON_BOOT=1`: `Serial` is the C3's USB Serial/JTAG. The C3 has
  no USB OTG, so HID will go over BLE and this setting stays.
- ESP-IDF driver logs are routed to the log port too, so they appear on the same port on every board.
- The S3 envs add the core's `USB` library (`lib_deps_usb`) and the `FS` include path (`usb_build_flags`): the USB
  library's MSC header includes `FS.h`, which PlatformIO's dependency finder does not resolve.

## Keyboard output (HID over USB and Bluetooth)
A key's HID actions (hotkey, text, media key, with delays) become keyboard and consumer-control reports
(`src/hid/hid_engine.c`):
- **Link:** USB when a computer has configured the USB device (and is not suspended while a computer is connected over
  Bluetooth), else Bluetooth when a bonded computer is connected and
  encrypted, else nothing: the press is dropped and the screen shows "No computer connected" (at most once per 5 s in
  the log). The status bar's USB / Bluetooth icons are bright while that link is up; Wi-Fi stays dim (Phase 2).
- **Reports:** a hotkey sends modifiers, modifiers + keys, modifiers, all up; text sends each character down and up; a
  media key sends the usage and 0. Delays wait on the loop task's clock, never blocking it.
- **Checks:** a press with any invalid action is dropped whole (more than 6 keys, modifier bits above GUI, usages
  outside 0x04–0xDD except the modifier usages 0xE0–0xE7, an unknown media key), with a log line.
- **Queue:** 256 reports (about 128 typed characters). A press that does not fit is dropped whole, with a log line; the
  press already queued finishes.
- **No stuck keys:** whatever a link was holding is released on that link before anything else when it comes back
  (link lost mid-press, USB taking over from BLE, cancel). A link that refuses reports for 1 s drops the queue.
- **Text:** printable ASCII, newline and tab with a US layout. Other characters are skipped with one log line per press.
- **Descriptor:** TinyUSB's standard keyboard (report ID 1, boot keyboard layout: modifiers, reserved, 6 keys; LED
  output) and consumer control (ID 4, one 16-bit usage), HID Usage Tables 1.4 pages 0x07 and 0x0C. The same bytes
  serve USB and BLE (`hid_descriptor.h`; a `static_assert` checks them against the TinyUSB macros).

### USB (7B, ES3C35P)
Arduino core TinyUSB: `USBHIDKeyboard` + `USBHIDConsumerControl` register the descriptor; reports go out through
`tud_hid_n_report()` without waiting (the Arduino `send` calls block up to 100 ms). Remote wakeup is announced: while
the host is suspended a key press wakes it if the host allowed it, the report itself is not sent. Boot protocol (BIOS)
gets the keyboard only. USB IDs: the core's defaults, VID 0x303A (Espressif) PID 0x1001, product and manufacturer
"DeckPult". Espressif gives out PIDs under its VID for open-source projects (github.com/espressif/usb-pids); DeckPult
should get its own before release. The C3 builds none of this (`capabilities.usb_hid` is false).

### Bluetooth (all boards)
HID over GATT on the core's NimBLE host, through its C API (`ble_hid.c`): HID service (report map, input reports for
keyboard and consumer, keyboard output report, control point, HID information), Battery (fixed 100 %; HOGP requires
it), Device Information (manufacturer, PnP ID: source USB-IF, VID 0x303A, PID 0x1001, version 1.0), appearance
"keyboard", one connection.

Why this stack (measured on the ESP32-2424S012, static RAM / flash of a sketch that only starts BLE HID):
| | static RAM | flash |
|---|---|---|
| no BLE | 14 600 | 295 924 |
| core NimBLE, C API (chosen) | 19 212 (+4.6 KB) | 600 533 (+305 KB) |
| core `BLE` library (`BLEHIDDevice`) | 19 068 (+4.5 KB) | 643 493 (+348 KB) |
| NimBLE-Arduino 2.6.0 | 23 812 (+9.2 KB) | 575 939 (+280 KB) |

The C API costs nothing extra to maintain (it ships with the pinned core, Apache-2.0, already built with bonding in
NVS), and it sets the security flags of each characteristic directly. NimBLE-Arduino is smaller in flash because it
builds its own trimmed host, but it is a second copy of NimBLE next to the core's, a new dependency and its own
configuration. A GATT data service for the host app (Phase 2) can be added to the same table.

Security:
- LE Secure Connections only, MITM, bonding; the deck shows a random 6-digit passkey (display only, never Just Works,
  never a fixed code; the code is never logged). Keys smaller than 16 bytes or an unauthenticated link are dropped.
- Every HID characteristic needs an encrypted, authenticated link, for reads, writes and notifications.
- Bonds live in NVS (core NimBLE store), up to 3. A 4th pairing removes the oldest bond (log line).
- **New pairings** are accepted while there is no bond, and for 2 minutes after power-on. Only then does the deck
  advertise as discoverable; afterwards it advertises to its bonded computers only (they reconnect by themselves),
  refuses passkey requests and repeated pairing from a known address, and drops a connection that is not encrypted
  within 10 s. So someone nearby cannot put a code over the deck in use; to pair another computer, restart the deck.
- The code screen covers the page until pairing succeeds, fails, times out or the computer disconnects, and wakes a
  sleeping screen; touches on it do nothing.

## Hardware test screen (gate check)
Flash the board's `-test` env. The screen shows:
- three areas **R**, **G**, **B** that must be pure red, green and blue in that order (wrong order → colour order or
  byte order is wrong in the profile);
- a white line on the outermost pixels — all four edges, or the full circle on the round board (missing or cut edge →
  offset or mirroring is wrong);
- the app name with the USB / Bluetooth / Wi-Fi icons (bright = connected), and below it **X … Y …**: touch anywhere and an orange dot follows the finger (filled while touching, a
  ring after lifting) with its coordinates. Top-left must read near 0 0, bottom-right near width−1 height−1. A ⚠ symbol
  instead of the coordinates means touch did not start (the serial log says why).

- a **Send Cmd+Space** button: sends GUI+Space through the chosen link (Spotlight on macOS, the Start menu on Windows;
  on iPad, with a keyboard connected, Spotlight). Without a computer it shows "No computer connected".

The backlight turns on only after the first frame is drawn, so a black screen with the backlight on would mean the
panel gets no picture; a completely dark screen means the backlight never came on (see the log).

The simulator renders the same screen: `simulator/build/deckpult-sim --board <id> --test-screen`.
