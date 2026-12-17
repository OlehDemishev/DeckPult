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
```
`--board` takes a profile id (`boards/<id>.json`); `--boards-dir <dir>` reads profiles from elsewhere.

## Tests (CTest)
- `protocol_fixtures` — decodes every `tests/protocol-fixtures/pb/*.pb` with nanopb (`PB_ENABLE_MALLOC`), re-encodes,
  requires identical bytes, then `pb_release`. Fails if no fixtures are found. Built with ASan + UBSan
  (`-DDECKPULT_SANITIZE=OFF` to disable); on Linux LeakSanitizer also checks that `pb_release` frees everything.
- `screenshot_<board>` + `screenshot_check_<board>` — for every `boards/*.json`: render headless, then check the PNG
  size matches the profile, the image is not blank, and round screens have masked corners. PNGs land in
  `build/screenshots/`.
