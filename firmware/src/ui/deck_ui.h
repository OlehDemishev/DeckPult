// Deck UI: draws the deck core's current page with LVGL and turns touches into presses. Plain LVGL, no Arduino: the
// simulator compiles this same file.
//
// Page modes: GRID (cols x rows, tiles of 1 or 2 cells per axis), RING (round screens; more tiles than fit are split
// into ring pages, a tap on the centre shows the next one), CAROUSEL (one tile per view, swipe sideways) and
// SINGLE_WIDGET (the first tile fills the screen). PAGE_MODE_UNSPECIFIED picks one by screen class (docs/BOARDS.md).
// Settings: brightness and sleep_after_s (screen off; the first touch only wakes it and is not passed on).
// Status icons, the pairing code and the "no computer" hint are link_ui.c's; deck_ui_build() initialises it.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "deck/deck_core.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int32_t width;
    int32_t height;
    bool round;
    deck_screen_class_t screen_class;
    bool usb_hid;          // board can act as a USB keyboard (capabilities.usb_hid)
    const char *app_name;  // from i18n/en.json "app.name"
} deck_ui_config_t;

// Backlight 0..100 %. The UI calls it when brightness changes and on sleep / wake.
typedef void (*deck_ui_backlight_cb)(uint8_t percent);

// Builds the UI for `deck` on `screen`. Call once; the deck's `changed` sink must forward to deck_ui_changed().
void deck_ui_build(lv_obj_t *screen, const deck_ui_config_t *cfg, deck_t *deck, deck_ui_backlight_cb backlight);
void deck_ui_changed(deck_change_t what, const char *key_id);

// For scripted taps (simulator): centre of the tile `key_id` on screen, if it is shown.
bool deck_ui_tile_center(const char *key_id, int32_t *x, int32_t *y);
bool deck_ui_sleeping(void);
// Turns a sleeping screen on (pairing code). No-op when awake, apart from restarting the sleep countdown.
void deck_ui_wake(void);

// Built-in icon ids ("sym:play", ...) -> LVGL symbol, or NULL. Uploaded icons arrive in Phase 3.
const char *deck_ui_symbol(const char *icon_id);

#ifdef __cplusplus
}
#endif
