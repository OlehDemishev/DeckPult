# firmware/
PlatformIO + Arduino core 3.x (pioarduino) + LVGL. Owner: Opus.

## Layout
- `platformio.ini` — one env per Tier 1 board plus a `*-test` env per board (hardware test screen); platform and LVGL
  are pinned.
- `scripts/board_profile.py` — pre-build script: reads `boards/<custom_board_profile>.json` and generates
  `deckpult_board.h` in the env's build directory: `DECKPULT_*` macros (screen, which display / touch / backlight /
  expander driver) and C++ constants in `deckpult::board` (every pin, bus setting and timing). A missing value, a
  `"TODO"`, an unknown driver or a chip that does not match the env stops the build with the profile path and field.
  It also sets the source filter so only this board's drivers are compiled.
- `include/lv_conf.h` — LVGL config, shared with `simulator/`.
- `src/ui/` — the UI, plain LVGL (no Arduino), compiled by the simulator too: `deck_ui.c` (placeholder deck) and
  `test_screen.c` (hardware test screen).
- `src/hw/` — the hardware layer (`hw.h` is its interface):
  - `display_rgb.cpp` (RGB panels: two PSRAM frame buffers, LVGL direct mode, bounce buffer, tear-free buffer swap) and
    `display_spi.cpp` (SPI / QSPI panels: two small DMA draw buffers in internal RAM, LVGL partial mode);
  - `touch.cpp` (LVGL pointer, coordinate mapping) + `touch_gt911.cpp`, `touch_cst816s.cpp`, `touch_st77922.cpp`;
  - `backlight_ledc.cpp`, `backlight_expander.cpp`, `expander_waveshare_mcu.cpp`, `i2c_bus.cpp`, `log.cpp`;
  - `panel_init_st77922_es3c35p.c` — the ES3C35P panel's init table (MIT, from xiaozhi-esp32; see the file header);
  - `hw_logic.c` — pure logic (touch records, mapping, backlight values, expander guard), unit-tested in `simulator/`.
- `src/vendor/` — Espressif esp_lcd panel drivers, copied unmodified (licence and `idf_component.yml` with version and
  commit next to each): `esp_lcd_gc9a01` 2.0.4, `esp_lcd_st77922` 2.1.1, both Apache-2.0. Vendored rather than pulled
  by the component manager, which needs a full ESP-IDF rebuild under pioarduino.
- `src/proto/` — generated nanopb code + vendored nanopb 0.4.9.3 runtime. Do not edit; regenerate with
  `scripts/gen-proto.sh`. Built with `PB_ENABLE_MALLOC` (pages, tiles, icon data are `FT_POINTER`).
- `src/main.cpp` — boot, display, touch, LVGL, placeholder UI or test screen, backlight on after the first frame.

| Env | Board profile | Display | Touch |
|---|---|---|---|
| `waveshare-7b` | `waveshare-esp32-s3-touch-lcd-7b` | RGB 1024×600 | GT911 (reset via IO expander) |
| `es3c35p` | `lcdwiki-es3c35p` | QSPI ST77922 320×480 | ST77922 built-in, I2C 0x55 |
| `esp32-2424s012` | `esp32-2424s012` | SPI GC9A01 240×240 round | CST816S/D |

Each env has a `-test` twin (`waveshare-7b-test`, …) that shows the hardware test screen instead of the deck.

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
pio run -e es3c35p                       # one env
pio run -e es3c35p-test -t upload        # flash the test screen
pio device monitor                       # serial log, 115200 baud
```

Build output goes to `firmware/.pio/` (gitignored).

## Flashing and the serial log, per board

### Waveshare ESP32-S3-Touch-LCD-7B
- **Cable:** the USB-C connector of the CH343 USB-to-UART chip (marked **UART1** per the board profile's notes; the
  vendor wiki calls it "USB TO UART"). Use it for flashing *and* for the log.
  The other connector (marked USB) is the ESP32-S3's native USB; with this firmware it shows nothing yet (USB HID comes
  next) but can power the board.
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
- **Log:** the firmware's own USB serial port (TinyUSB CDC). It appears a second or two after reset and may have a
  different name than the port used for flashing; pick it with `pio device monitor -p <port>` if asked. Lines printed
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
- ES3C35P: `ARDUINO_USB_MODE=0`, `ARDUINO_USB_CDC_ON_BOOT=1`: `Serial` is a TinyUSB CDC port on the native connector.
  When USB HID is added, the board becomes a CDC + HID composite device, so the log stays where it is.
- ESP32-2424S012: `ARDUINO_USB_MODE=1`, `ARDUINO_USB_CDC_ON_BOOT=1`: `Serial` is the C3's USB Serial/JTAG. The C3 has
  no USB OTG, so HID will go over BLE and this setting stays.
- ESP-IDF driver logs are routed to `Serial` too, so they appear on the same port on every board.

## Hardware test screen (gate check)
Flash the board's `-test` env. The screen shows:
- three areas **R**, **G**, **B** that must be pure red, green and blue in that order (wrong order → colour order or
  byte order is wrong in the profile);
- a white line on the outermost pixels — all four edges, or the full circle on the round board (missing or cut edge →
  offset or mirroring is wrong);
- the app name, and below it **X … Y …**: touch anywhere and an orange dot follows the finger (filled while touching, a
  ring after lifting) with its coordinates. Top-left must read near 0 0, bottom-right near width−1 height−1. A ⚠ symbol
  instead of the coordinates means touch did not start (the serial log says why).

The backlight turns on only after the first frame is drawn, so a black screen with the backlight on would mean the
panel gets no picture; a completely dark screen means the backlight never came on (see the log).

The simulator renders the same screen: `simulator/build/deckpult-sim --board <id> --test-screen`.
