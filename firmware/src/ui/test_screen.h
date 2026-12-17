// Hardware test screen (firmware envs *-test, simulator --test-screen). Plain LVGL, no Arduino.
//
// Shows what the owner checks on a new board: pure red, green and blue areas labelled R, G, B (colour order and byte
// order), a white outline on the outermost pixels (offset, mirroring, round mask), and a marker that follows the
// finger with its coordinates (touch mapping). Text is only letters, digits, symbols and the app name.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "deck_ui.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

// `touch_ok` false shows a warning symbol instead of coordinates. Touches on `screen` move the marker.
void deck_test_screen_build(lv_obj_t *screen, const deck_ui_config_t *cfg, bool touch_ok);

// Moves the marker to (x, y) and shows the coordinates; filled while pressed, a ring after release.
// Called by the screen's own touch handler; the simulator calls it directly for screenshots.
void deck_test_screen_show_touch(int32_t x, int32_t y, bool pressed);

#ifdef __cplusplus
}
#endif
