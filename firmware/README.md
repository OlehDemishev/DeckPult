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
- `scripts/gen_strings.py` — generates `deck_strings.h` from `i18n/en.json`, `de.json` and `uk.json`: the texts of the
  firmware's own screens (pairing, update, hints) in all three languages, and the labels of the default layout, which stay
  English. The computer names the language in `SettingsUpdate`; the deck keeps it. Until then it is English. A missing key stops the build with its name. `DECKPULT_I18N_DIR=<dir>` builds against another catalog.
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
    `usb_hid.cpp` (S3 boards with `capabilities.usb_hid`) and `ble_hid.c` (`capabilities.ble`; also the Bluetooth
    data service) — see "Keyboard output" and "Host link";
  - `usb_link.cpp` (every board) and `wifi_link.cpp` (`capabilities.wifi`), interface `device_link.h` — the data
    links to the host app, see "Host link".
- `src/link/` — the host link as plain C, compiled and tested by the simulator too (docs/LINK.md): `link_frame.c`
  (USB frames: COBS + CRC-32, streaming decoder), `link_ble.c` (Bluetooth: RX pieces into the decoder, TX frames cut
  to ATT MTU - 3, connection generations), `link_channel.c` + `link_crypto_mbedtls.c` (Wi-Fi handshake and
  AES-256-GCM; mbedTLS from the core on the device), `link_session.c` (Hello, HelloAck, Ping/Pong, timeouts, rule 2),
  `link_manager.c` (best link, KeyEvents once, uploads and lost links, WifiConfig, WifiStatus), `wifi_logic.c`
  (join / find host / back-off decisions, disconnect reasons).
- `src/version.h` — the firmware version sent in `Hello` (the one place it is written).
- `src/vendor/` — Espressif esp_lcd panel drivers, copied unmodified (licence and `idf_component.yml` with version and
  commit next to each): `esp_lcd_gc9a01` 2.0.4, `esp_lcd_st77922` 2.1.1, both Apache-2.0. Vendored rather than pulled
  by the component manager, which needs a full ESP-IDF rebuild under pioarduino.
- `src/proto/` — generated nanopb code + vendored nanopb 0.4.9.3 runtime. Do not edit; regenerate with
  `scripts/gen-proto.sh`. Built with `PB_ENABLE_MALLOC` (pages, tiles, icon data are `FT_POINTER`).
- `src/main.cpp` — boot, USB, display, touch, LVGL, LittleFS + deck + UI (or the test screen), backlight on after the
  first frame, then the host links and Bluetooth. The loop task runs link events, the link manager, the HID engine and
  LVGL. KeyEvents go to the host on the best link.

| Env | Board profile | Display | Touch |
|---|---|---|---|
| `waveshare-7b` | `waveshare-esp32-s3-touch-lcd-7b` | RGB 1024×600 | GT911 (reset via IO expander) |
| `es3c35p` | `lcdwiki-es3c35p` | QSPI ST77922 320×480 | ST77922 built-in, I2C 0x55 |
| `esp32-2424s012` | `esp32-2424s012` | SPI GC9A01 240×240 round | CST816S/D |

Each env has a `-test` twin (`waveshare-7b-test`, …) that shows the hardware test screen instead of the deck.

`es3c35p-dev` is the normal firmware that also takes updates signed with this computer's test key; run
`scripts/firmware-dev-key.sh` before the first build. Never ship it.

## Firmware updates
`src/update/`, protocol and reasons in docs/FIRMWARE-UPDATE.md. `fw_update.c` checks the signed header and the image, `fw_slot.cpp` writes to
the slot that is not running and decides about a new firmware's first start (`fw_trial.c`): it is kept after 20 s of the main loop if
display, touch, storage and links started, otherwise the bootloader goes back. The Arduino core would keep it before `setup()`;
`verifyRollbackLater()` stops that. A flash over USB is not such a first start and is kept at once.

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
- **Uploaded icons** (docs/EDITOR.md "Icons"): `icons/<id>` (the icon file + CRC-32). An `IconChunk` is checked byte by
  byte as it arrives (header, length, palette indexes; id, chunk size 1 to 4 096 and total size before anything is
  allocated or written) and appended to `icons/upload.tmp`, never collected in RAM; after the last chunk the SHA-256
  (mbedTLS from the core) must give the id, then the CRC is appended and the file renamed into place. Offset 0
  (re)starts an upload; a gap, another total or a lost link drops it. Errors: `BAD_ICON_CHUNK`, `STORAGE_FULL` when
  the flash is full (the deck keeps running). At boot `upload.tmp` and icons with a bad CRC are removed.
- **Icons the layout uses** are listed once at boot and after a commit (one page decoded at a time, the list grows as
  needed); `LayoutState.missing_icons` comes from that list. Then every stored icon the active layout does not use is
  deleted. Power loss during that is harmless: the next boot repeats it for the layout that is active on flash.
- **Read-back**: `LayoutPageRequest` answers with the stored page bytes as they are (no decoding; the envelope header
  is written in front of them in the same buffer), the default layout too (revision 0); `IconRequest` with up to
  4 096 bytes read from flash at the offset.
- **Memory on the S3 boards**: page and icon files read from flash, encoded answers, icon images and large Wi-Fi sends
  are allocated in PSRAM (`deck_big_alloc`, falling back to the normal heap; the C3 has none). The internal heap is
  short: about 38 KB free on the ES3C35P with Wi-Fi, Bluetooth and USB running.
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

## Page swipes: the presenter (boards with PSRAM and a TE line)

On the ES3C35P a swipe does not go through LVGL. `ui/deck_ui.c` keeps *pictures* of the current page and of the pages a
swipe can reach (`ui/deck_pagecache.c`: LRU of 5 slots, 300 KB each in PSRAM, panel orientation, bytes swapped). They are
made one small piece per timer pass (24 rows of a hidden copy of the page, or a quarter of the frame buffer for the shown
page) only while nothing is touched, so a drag never renders. During a drag and the settle animation the `present` task
of `hw/display_spi.cpp` (core 0, priority 22, 2.3 KB stack) composes each 20-row strip straight from the pictures into
half of `draw_buf[1]` while the other half is on its way to the panel, once per TE pulse (`ui/deck_present.c`: slide, zoom, grow,
fade, rubber band). The settle runs on the task's clock (`ui/deck_curve.c`: starts with the finger's speed, no overshoot).
Ownership: from `start()` to `finish()` `flush_cb` only writes `panel_fb`; `finish()` sends `panel_fb` whole. The page
switch itself (flash read, rebuild, redraw) happens after the animation, because a flash read stops the other core's cache.
The 7B has its own presenter (`hw/display_rgb.cpp`): 3 pictures of 1.2 MB, put together by a DMA channel in the bounce buffers of the
panel, one new position per frame; a fade is a change halfway. For the first 30 page moves it logs frames, the time per strip, the least time left, late strips and slips.
Env `waveshare-7b-perf` swipes by itself, compares picture rows and tests the IO expander.
Without a presenter (simulator, C3) the LVGL overlay path is used. Details: comments in `ui/deck_presenter.h` and `ui/deck_ui.c` ("Page presenter glue").

Measuring: `pio run -e es3c35p-perf` (`src/perf/perf.h`): one `PERF g=...` line per gesture, synthetic touches, HID /
KeyEvent / EncoderEvent sinks that only count. `-D DECKPULT_PERF_SCRIPT=0` = real fingers only.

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
- **Log:** the firmware's own USB serial port (TinyUSB CDC; the board is a CDC + HID keyboard composite device), which
  is also the host app's data port: frames and log lines share it, each log line ends with a 0x00 byte (a monitor
  shows it as `\0` or nothing), and an open DeckPult app shows the log lines in its own log. It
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
- **Log:** `pio device monitor` on the same port. As on the ES3C35P, the boot log is replayed when the monitor connects,
  and the port is shared with the host app's frames (log lines end with 0x00). The monitor and the app cannot have the
  port open at the same time.

### Why these USB settings (`platformio.ini`)
- 7B: `ARDUINO_USB_MODE=0` (TinyUSB, needed for USB HID on the native port), `ARDUINO_USB_CDC_ON_BOOT=0`: `Serial` is
  UART0, which goes to the CH343 connector.
- ES3C35P: `ARDUINO_USB_MODE=0`, `ARDUINO_USB_CDC_ON_BOOT=0`, `DECKPULT_LOG_USB_CDC=1`: the log goes to a TinyUSB CDC
  port (`DataSerial` in `usb_hid.cpp`, the host app's data port too) on the native connector, next to the HID keyboard.
  The 7B has the same CDC port for the app's data; its log stays on UART0. CDC-on-boot is off because
  with it the core starts USB before `setup()`, and the configuration descriptor (remote wakeup) can no longer be set.
- ESP32-2424S012: `ARDUINO_USB_MODE=1`, `ARDUINO_USB_CDC_ON_BOOT=1`: `Serial` is the C3's USB Serial/JTAG. The C3 has
  no USB OTG, so HID will go over BLE and this setting stays.
- ESP-IDF driver logs are routed to the log port too, so they appear on the same port on every board. Where the log
  shares the data port, the ROM printf path is switched off (`setDebugOutput(false)`) so nothing writes past the mux.
- The S3 envs add the core's `USB` library (`lib_deps_usb`) and the `FS` include path (`usb_build_flags`): the USB
  library's MSC header includes `FS.h`, which PlatformIO's dependency finder does not resolve.

## Host link (USB serial, Bluetooth and Wi-Fi)
The deck talks to the DeckPult app as docs/LINK.md describes. The link code is plain C in `src/link/` (tested in the
simulator); `src/hw/usb_link.cpp`, `src/hw/ble_hid.c` and `src/hw/wifi_link.cpp` run it on the device; `main.cpp` wires the link manager
to the deck core (`deck_handle_host_message`, `deck_link_lost`, the `send_key_event` sink). Not in the `*-test` envs.

**Answers for the editor** (docs/EDITOR.md). `LayoutState` goes to the best link after its `HelloAck` (after
`WifiStatus`), to the next best link when the best one is lost or times out, and to the link that sent a
`LayoutCommit` that took effect or the last chunk of a stored icon, before the `Pong` of the host's next `Ping`.
`LayoutPageRequest` / `IconRequest` are answered on their link, errors with `in_reply_to`. Envelopes over 512 bytes
(a `LayoutPage` of up to 33 KB, an `IconChunk` of 4 KB, a long `LayoutState`) are handed to the transport without a
copy (`send_owned`) and framed while they are sent: USB keeps their place among the queued frames and log lines and
streams the COBS frame from the USB task (at most 4 waiting); Bluetooth leaves a marker in its TX ring and sends the
frame piece by piece from the pump (at most 4 waiting); Wi-Fi seals them into a buffer of their own on the Wi-Fi task.
The loop task never waits for any of them; one large message at a time is what LINK.md rule 7 asks of the host.

**Hello.** `device_id` = `dp-` + the Wi-Fi station MAC as 12 lowercase hex digits (the same on every link),
`board_id` and screen from the board profile, capabilities from the profile (`usb_hid`, `ble`, `wifi`,
`touch.points`, `memory.psram_mb > 0`), `firmware_version` from `src/version.h`.

**Threads.** The loop task owns the link manager, the deck and LVGL. A USB task (`usb_io`, priority 3) owns the port;
NimBLE's host task decodes Bluetooth data; a Wi-Fi task (`wifi`, priority 2, 6 KB stack) does joining, mDNS,
connecting, the WebSocket and the encryption. They hand envelopes and events to loop() through queues; nothing on the
loop task waits for a port, the radio or the network.

**USB.** S3 boards: a TinyUSB CDC port next to HID (`DataSerial`). ESP32-C3: the USB Serial/JTAG port (`Serial`).
- Sending: frames and log lines go into one ring buffer (8 KB on S3, 4 KB on C3), each unit whole or not at all, under
  a spinlock, from any task. The USB task writes only what the port can take now (`availableForWrite`, write timeout 0),
  so a computer that does not read never blocks anything; while the port is closed the ring is emptied. Log lines and
  frames are therefore never interleaved, also not from other tasks (ESP-IDF logs, LVGL logs, Wi-Fi task).
- Receiving: the core's driver queues 4 KB (`setRxBufferSize(4096)`, default 256); the USB task empties it every 2 ms
  (or sooner) into the streaming frame decoder. Envelopes go to loop() through a 16-entry queue; their memory comes from
  a receive budget shared with Wi-Fi: 44 KB internal RAM on the C3 (one 33 KB envelope + CRC, including the moment it grows from 8 KB),
  256 KB PSRAM on the S3 boards. When the budget is nearly used, the task stops reading and the bytes wait in the
  driver's 4 KB. loop() takes up to 8 envelopes per pass. If the app sends faster than that for long (many full layout
  pages while the deck writes flash), the driver's buffer overflows and a frame is lost (the deck answers the next
  layout message with `BAD_LAYOUT`): see "Known limits".
- Rate: at full speed USB the C3 can receive about 1 MB/s, so 4 KB lasts ~4 ms: the USB task (priority 3, above the
  loop task) keeps up as long as nothing at a higher priority runs for longer; flash erases stall it but the USB
  hardware then refuses (NAKs) further packets, so nothing is lost there.
- Session: the USB session listens from boot; Ping `seq` 1 opens it. On S3 boards closing the port (DTR) ends it.

**Bluetooth** (every board; `ble_hid.c` + `link/link_ble.c`). A GATT service next to HID on the keyboard's connection,
UUIDs and properties as in docs/LINK.md; the service is not advertised.
- Security: RX (write, write without response) has NimBLE's `WRITE_ENC | WRITE_AUTHEN` flags. The TX CCCD that NimBLE
  creates by itself is writable without any security unless the characteristic also has
  `BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC | _AUTHEN` (checked in the core's esp-nimble source, `ble_gatts.c`), so it has
  them. With `sm_sc_only` NimBLE then also wants a 16-byte key. On top, the RX callback checks the connection and its
  authentication, and the transport opens only for a subscription on an authenticated link. HID, pairing and their
  security are unchanged; the HID reports' CCCDs keep NimBLE's default.
- Transport: up when the computer subscribed to TX on an encrypted, authenticated link; down when it unsubscribes or
  disconnects. The session then listens like USB (Ping `seq` 1 → Hello). NimBLE stores a bonded computer's
  subscriptions in NVS, at most 8 for all bonds; so the deck deletes a stored TX subscription at once (the app subscribes
  on every connection anyway). NimBLE's own answer to a full store is to unpair the oldest other computer; the deck
  drops a subscription other than the HID reports' instead (`store_status`).
- Several computers (D-074): `LINK_BLE`, `LINK_BLE_2`, `LINK_BLE_3` are the links of the three connection slots, `ble`,
  `ble2`, `ble3` in the log. Each has its own `link_ble_t` (~0.9 KB static) and TX ring (heap, PSRAM on the S3 boards;
  6 KB of internal RAM on the C3).
- Receiving: NimBLE's host task feeds each write to the streaming frame decoder (memory from the shared receive
  budget). Whole envelopes go to loop() through an 8-entry lock-free queue, tagged with the connection's generation;
  a full queue drops the envelope (the host's Ping then times out, rule 3). A half-received frame is dropped and its
  memory returned on disconnect or unsubscribe. Checking the CRC of a 33 KB envelope takes a few milliseconds on the
  host task; nothing there waits for loop().
- Sending: whole frames into a TX ring (4 KB on S3, 2 KB on C3; a frame is queued whole or refused, and a refused
  message is lost, never sent twice). After the HID engine has run, loop() sends up to 4 pieces per pass, each at most
  ATT MTU - 3 and never across two frames, so a lost piece costs one frame. A piece goes out only while at least 12 of
  NimBLE's 36 mbufs are free, so a key report always finds a buffer (deck -> host messages are small: Pong, KeyEvent,
  WifiStatus, Error); when NimBLE has no buffer the same piece is sent again later. `ble_hid.c` counts only HID
  notifications against its in-flight limit (NimBLE reports both kinds with `BLE_GAP_EVENT_NOTIFY_TX`, from inside
  `ble_gatts_notify_custom`).
- Reconnects: every open and close bumps a generation, published with the up bit in one word. loop() reports down
  before up even when a fast reconnect happened in between, drops envelopes of any other generation, and empties TX on
  every change: nothing of one connection reaches the next session.
- `WifiConfig` is accepted over Bluetooth as over USB.

**Wi-Fi** (all three boards have `capabilities.wifi`; on the ESP32-2424S012 the Wi-Fi link is left out of the build
for now, `DECKPULT_WIFI_LINK=0`, because it does not fit the OTA slot: see "Memory").
- Station mode only, started only when a network is configured. `WifiConfig` is accepted over USB and Bluetooth; over
  Wi-Fi or with a key that is not 32 bytes it gets `Error` `UNEXPECTED_MESSAGE`. Stored in NVS
  namespace `dp-wifi` (ssid, pass, host, key, addr, port), plain form (docs/LINK.md); `esp_wifi` keeps the
  credentials in RAM only (`WIFI_STORAGE_RAM`). An empty `ssid` forgets everything. The password and the key are never
  logged; the log shows the ssid and the host id.
- `WifiStatus` on every change (state, ssid, ip) to the best link, and after a link's HelloAck if it is the best one.
  Wrong password vs network not found: ESP-IDF reasons 201/210/211 → `NETWORK_NOT_FOUND` at once; 15/204/202/14
  (handshake failures) → `WRONG_PASSWORD` after two in a row before the deck ever joined; others → `CONNECTING`.
- Host: mDNS query `_deckpult._tcp`, the answer with TXT `id=<host_id>`; else `host_address`:`port` (a `.local` name is
  resolved with mDNS). WebSocket client at `/deck` with ESP-IDF's `esp_transport_ws` (in the pinned core, no new
  dependency, no Origin header, no HTTP server), then the DPW1 handshake and AES-256-GCM (`link_channel.c`). Anything
  malformed, text, fragmented, too long or not decrypting ends the connection. Back-off 1 s, 2 s, 4 s … 30 s for both
  joining and finding the host.
- ESP32-C3 with Bluetooth: `esp_wifi_set_ps(WIFI_PS_MIN_MODEM)` (the IDF default, set explicitly). ESP-IDF v5.5 Wi-Fi
  guide, "Station Sleep": in coexistence mode Wi-Fi is only active in its time slice even with `WIFI_PS_NONE`
  (https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32c3/api-guides/wifi.html); the coexistence guide's memory
  advice is in https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32c3/api-guides/coexist.html.
- Status icon: dim = off, blue = joining or looking for the computer, bright = connected to the app, amber = wrong
  password or network not found.

**Known limits.** No application-level flow control: the app should wait for an answer (or at least pace) between big
`LayoutPage` messages. Only the hardware can confirm: USB CDC data next to HID on both S3 boards, the C3's shared port
under load, Wi-Fi + Bluetooth together on the C3 (heap), mDNS on real networks, the 15 s timeout with a sleeping Mac,
everything in risk test R1 below (Bluetooth data next to HID on macOS and Windows, MTU, throughput, key latency while
data flows).

### Memory
Static RAM / flash (app image) from `pio run`, before → after the host link:

| Env | RAM | Flash |
|---|---|---|
| waveshare-7b | 67 044 → 100 556 | 1 303 009 → 1 941 137 (of 6 553 600) |
| es3c35p | 68 520 → 102 752 | 1 307 998 → 1 936 926 (of 6 553 600) |
| esp32-2424s012 (as built: `DECKPULT_WIFI_LINK=0`) | 24 956 → 31 492 | 1 206 557 → 1 223 775 (of 1 835 008) |
| esp32-2424s012 with the Wi-Fi link | 24 956 → 55 580 | 1 206 557 → 1 942 685: **does not fit**, 107 677 over |
| *-test envs | 66 276 → 74 644, 67 752 → 76 832, 24 204 → 29 508 | 1 288 573 → 1 293 881, 1 277 686 → 1 274 334, 1 182 999 → 1 187 981 |

Bluetooth data link (this change), static RAM / flash before → after:

| Env | RAM | Flash |
|---|---|---|
| waveshare-7b | 100 556 → 105 580 (+5 024) | 1 941 181 → 1 943 289 (+2 108) |
| es3c35p | 102 752 → 107 792 (+5 040) | 1 936 970 → 1 939 106 (+2 136) |
| esp32-2424s012 | 31 492 → 34 468 (+2 976) | 1 223 813 → 1 226 475 (+2 662), 608 533 bytes left in the 1 835 008-byte slot |
| waveshare-7b-test | 74 644 → 75 588 (+944) | 1 293 909 → 1 294 705 (+796) |
| es3c35p-test | 76 832 → 77 760 (+928) | 1 274 378 → 1 275 174 (+796) |
| esp32-2424s012-test | 29 508 → 30 428 (+920) | 1 188 019 → 1 189 057 (+1 038) |

Uploaded icons and read-back (Phase 3), static RAM / flash before → after:

| Env | RAM | Flash |
|---|---|---|
| waveshare-7b | 105 580 → 107 396 (+1 816) | 1 943 289 → 1 954 845 (+11 556) |
| es3c35p | 107 792 → 109 616 (+1 824) | 1 939 106 → 1 950 758 (+11 652) |
| esp32-2424s012 | 34 468 → 36 284 (+1 816) | 1 226 475 → 1 238 671 (+12 196), 596 337 bytes left in the slot |
| waveshare-7b-test | 75 588 → 75 996 (+408) | 1 294 705 → 1 295 329 (+624) |
| es3c35p-test | 77 760 → 78 176 (+416) | 1 275 174 → 1 275 818 (+644) |
| esp32-2424s012-test | 30 428 → 30 836 (+408) | 1 189 057 → 1 189 809 (+752) |

Most of the static RAM is the UI's table of converted icon images (24 entries). At run time: a converted icon is 3 bytes
a pixel at its shown size (RGB565 + alpha; 32 x 32 = 3 KB, 80 x 80 = 19 KB), shared by the tiles of a page and freed
on a page change; an icon upload holds one SHA-256 state (~0.2 KB) and the chunk being decoded; a page answer holds
the page once (up to 33 KB, PSRAM on the S3 boards); the list of used icons is 24 bytes an icon.

The static RAM is the TX ring (4 KB S3, 2 KB C3) and the link state (~0.9 KB with the decoder and a frame buffer); the
test envs keep only the state (the ring is never used there). At run time Bluetooth data adds nothing outside the
shared receive budget: a received envelope's memory comes from it, so on the C3 one 33 KB envelope can be on its way
over USB or over Bluetooth, not over both at once (the second one is dropped; the host's Ping then times out). The C3
with the Wi-Fi link would now be about 2.7 KB further over its slot.

The ESP32-2424S012 with Wi-Fi is 1 900 417 bytes without mDNS, still 65 KB over. ESP-IDF's Wi-Fi stack (net80211,
lwIP, wpa_supplicant, pp, the rest of mbedTLS) is about 0.6 MB. Decision D-028: this
env builds with `DECKPULT_WIFI_LINK=0` (Hello says `wifi: false`) and keeps two app slots (D-044). Ways back, if R1 fails:
one app slot of ~3.6 MB with another update scheme, or an image at least 110 KB smaller (a digits-only font for the
pairing code saves 97 KB, no mDNS 42 KB); both also need more free memory, see below.

Receive memory on the ESP32-C3: the frame decoder grows 256 B … 8 KB, then straight to the maximum (33 028 B), so the
largest moment is one realloc holding 8 KB + 33 KB; the receive budget (44 KB) counts that peak. A contiguous 33 KB
block must be free at that moment: with Bluetooth on and no Wi-Fi that is likely but only the device can show it
(`heap_caps_get_largest_free_block` in the boot log line "UI ready").

## Keyboard output (HID over USB and Bluetooth)
A key's HID actions (hotkey, text, media key, with delays) become keyboard and consumer-control reports
(`src/hid/hid_engine.c`):
- **Link:** USB when a computer has configured the USB device (and is not suspended while a computer is connected over
  Bluetooth), else Bluetooth when a bonded computer is connected and
  encrypted, else nothing: the press is dropped and the screen shows "No computer connected" (at most once per 5 s in
  the log). The status bar shows its link icons only while no computer is connected. The USB / Bluetooth icons are bright while that link is up (USB also while the app has a USB
  session); the Wi-Fi icon shows the Wi-Fi state (see "Host link").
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
"keyboard", up to three connections (`LINK_BLE_COUNT`; NimBLE in the core is built for 3).

The deck advertises beside its connections while a slot is free and pairing is open or a bonded computer is away, and
never while a connection still has to authenticate. Reports, their readable values and the LED state are kept per
connection. When another computer becomes active, a key still held is released on the connection it was pressed on.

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
configuration. The data service for the host app is in the same table ("Host link", Bluetooth).

Security:
- LE Secure Connections only, MITM, bonding; the deck shows a random 6-digit passkey (display only, never Just Works,
  never a fixed code; the code is never logged). Keys smaller than 16 bytes or an unauthenticated link are dropped.
- Every HID characteristic needs an encrypted, authenticated link, for reads, writes and notifications.
- Bonds live in NVS (core NimBLE store), up to 3. A 4th pairing removes the oldest bond whose computer is not connected (log line).
- **New pairings** are accepted while there is no bond, and for 2 minutes after power-on. Only then does the deck
  advertise as discoverable; afterwards it advertises to its bonded computers only (they reconnect by themselves),
  refuses passkey requests and repeated pairing from a known address, and drops a connection that is not encrypted
  within 10 s. So someone nearby cannot put a code over the deck in use; to pair another computer, restart the deck.
- The code screen covers the page until pairing succeeds, fails, times out or the computer disconnects, and wakes a
  sleeping screen; touches on it do nothing.

### Risk test R1: HID and data on one Bluetooth connection (on a board)
D-027 and the Bluetooth part of docs/LINK.md stay provisional until this passes on macOS and on Windows. Use the
ESP32-2424S012 (Bluetooth is its only HID link) and one S3 board. A GATT client that can write hex and
subscribe can stand in for the app (for example LightBlue on macOS, Microsoft's Bluetooth LE Explorer on
Windows). Watch the deck's log throughout (`pio device monitor`).
1. Flash the normal env (not `-test`). Remove the deck from the computer's Bluetooth devices if it was paired before;
   power-cycle the deck so the 2-minute pairing window is open.
2. Pair the deck in the system's Bluetooth settings; type the 6-digit code from the deck's screen. Expect the
   Bluetooth icon bright, `ble: pairing done` and `ble: computer connected (encrypted, authenticated)` in the log.
3. HID alone: tap a hotkey tile and a media tile; the computer reacts.
4. In the GATT client, find service `321d0001-f23a-4a49-81aa-393886b936f1` on the connected deck (the system keeps
   its connection; the client must not need to pair again). Check RX `…0002` (write, write without response) and TX
   `…0003` (notify).
5. Subscribe to TX. Log: `link ble: computer subscribed to data; waiting for Ping seq 1`.
6. Write `000408016205e194f9b200` to RX (Ping, seq 1, as one frame), once with response, once without. Expect one TX
   notification per write, or several pieces if the MTU is small: the Hello frame (starts and ends with `00`), and
   `link ble: session started by the host` in the log.
7. HID and data at once: while subscribed, tap hotkey tiles repeatedly and write the frame of step 6 every second.
   Keys arrive without extra delay, every write gets its Hello, nothing disconnects. Note the MTU the client reports.
8. Unsubscribe: log `link ble: data transport gone`; keys still work. Subscribe again and repeat step 6.
9. Power-cycle the deck: the system reconnects the keyboard by itself; the client finds the service again,
   subscribes, step 6 works. Keys work before and after.
10. Optional security check: remove the deck on the computer only (the deck keeps its bond), reconnect with the GATT
    client and write RX: the write must fail with insufficient authentication or encryption, and the deck drops the
    connection within 10 s.
11. Repeat 1–9 on Windows. Record OS versions, client, MTU, and anything that differed, in the PR.

**Several computers (D-074), with two paired computers that run the app:**
1. Connect both over Bluetooth, no USB. Log: `computer connected … slot 1`, then `slot 2`; swipe up: a key for each.
2. Choose each in turn: hotkeys and tiles reach that computer only, without extra delay.
3. Put the active one to sleep and wake it; do the same with the other. The choice comes back, nothing has to be paired again.
4. Restart the deck: both reconnect by themselves. More than 2 minutes later a phone must not find the deck.
5. Note `heap` from the log with both connected, on the C3 above all.

The macOS and Windows apps speak Bluetooth now: start with them (steps 1–3, then the deck must appear in the app's menu as
connected while the keys keep working). The GATT client steps find the cause when the app does not connect.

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
