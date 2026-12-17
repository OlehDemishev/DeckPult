# simulator/
The firmware UI (`firmware/src/ui/`, same sources, same `firmware/include/lv_conf.h`) built for the desktop, plus the
C++ tests. Renders any board profile's resolution and shape; round screens get a circular mask. Owner: Opus.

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

## Tests (CTest)
- `protocol_fixtures` — decodes every `tests/protocol-fixtures/pb/*.pb` with nanopb (`PB_ENABLE_MALLOC`), re-encodes,
  requires identical bytes, then `pb_release`. Fails if no fixtures are found. Built with ASan + UBSan
  (`-DDECKPULT_SANITIZE=OFF` to disable); on Linux LeakSanitizer also checks that `pb_release` frees everything.
- `hw_logic` — unit tests for `firmware/src/hw/hw_logic.c`: GT911, CST816 and ST77922 touch records, touch coordinate
  mapping (swap/mirror/clamp), 4-pixel alignment of partial updates, backlight values (LEDC duty, inverted expander PWM
  with the vendor's clamp at 97) and the IO expander guard that keeps the USB/CAN select bit low. ASan + UBSan.
- `test_screen_<board>` + `test_screen_check_<board>` — renders the hardware test screen (`--test-screen`, touch marker
  placed near the bottom) and checks pure red, green and blue areas and the white outline on the outermost pixels.
- `screenshot_<board>` + `screenshot_check_<board>` — for every `boards/*.json`: render headless, then check the PNG
  size matches the profile, the image is not blank, and round screens have masked corners. PNGs land in
  `build/screenshots/`.
