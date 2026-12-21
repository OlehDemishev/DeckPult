// Hardware test screen (firmware envs *-test, simulator --test-screen). Plain LVGL, no Arduino.
//
// Shows what the owner checks on a new board: pure red, green and blue areas labelled R, G, B (colour order and byte
// order), a white outline on the outermost pixels (offset, mirroring, round mask), a marker that follows the
// finger with its coordinates (touch mapping), the USB / Bluetooth status icons and a button that sends Cmd+Space
// through the chosen link (HID). Coordinates are digits and symbols; the button text comes from i18n.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "deck_ui.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

// `touch_ok` false shows a warning symbol instead of coordinates. Touches on `screen` move the marker. The button
// calls `send_hotkey` when pressed. Call link_ui_init() first (status icons, pairing code).
void deck_test_screen_build(lv_obj_t *screen, const deck_ui_config_t *cfg, bool touch_ok, void (*send_hotkey)(void));

// Centre of the Cmd+Space button (for scripted taps in the simulator).
bool deck_test_screen_button_center(int32_t *x, int32_t *y);

// Moves the marker to (x, y) and shows the coordinates; filled while pressed, a ring after release.
// Called by the screen's own touch handler; the simulator calls it directly for screenshots.
void deck_test_screen_show_touch(int32_t x, int32_t y, bool pressed);

#ifdef __cplusplus
}
#endif
