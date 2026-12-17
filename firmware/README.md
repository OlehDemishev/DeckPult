# firmware/
PlatformIO + Arduino core 3.x (pioarduino) + LVGL. Owner: Opus.

## Layout
- `platformio.ini` — one env per Tier 1 board; platform and LVGL are pinned.
- `scripts/board_profile.py` — pre-build script: reads `boards/<custom_board_profile>.json` and generates
  `deckpult_board.h` in the env's build directory (screen size, shape, screen class, USB HID, app name from
  `i18n/en.json`). A missing profile, or a missing/`TODO` value in one of those fields, fails the build. Other fields may
  stay `TODO`. Runtime profile loading (pins, drivers) is Phase 1.
- `include/lv_conf.h` — LVGL config, shared with `simulator/`.
- `src/ui/` — the UI, plain LVGL (no Arduino), compiled by the simulator too.
- `src/proto/` — generated nanopb code + vendored nanopb 0.4.9.3 runtime. Do not edit; regenerate with
  `scripts/gen-proto.sh`. Built with `PB_ENABLE_MALLOC` (pages, tiles, icon data are `FT_POINTER`).
- `src/main.cpp` — boot, LVGL, placeholder UI, serial log (115200 baud).

**Phase 0 has no display or touch driver.** LVGL renders into a 10-line buffer whose flush callback discards the
pixels; nothing appears on the panel. Real drivers are Phase 1 (hardware gate) — golden rule 2: no guessed pins or init
sequences.

| Env | Board profile | Notes |
|---|---|---|
| `waveshare-7b` | `waveshare-esp32-s3-touch-lcd-7b` | S3 N16R8, OPI PSRAM, USB-OTG mode |
| `es3c35p` | `lcdwiki-es3c35p` | S3 N16R8, OPI PSRAM, USB-OTG mode |
| `esp32-2424s012` | `esp32-2424s012` | C3, no PSRAM; flash size unknown (profile `TODO`), board default 4 MB is used |

## Commands
PlatformIO Core 6.x (`pip install platformio`, or `~/.local/bin/pio` here). The first build downloads the platform and
toolchains into `~/.platformio` (several GB).

```sh
cd firmware
pio run                        # build all three envs
pio run -e waveshare-7b        # one env
pio run -e es3c35p -t upload   # flash (hardware)
pio device monitor             # serial log
```

Build output goes to `firmware/.pio/` (gitignored).
