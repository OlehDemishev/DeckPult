// Placeholder deck UI (Phase 0). Plain LVGL, no Arduino: the simulator compiles this same file.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

// Screen classes from docs/BOARDS.md; the board profile's "screen_class" picks one.
typedef enum { DECK_SCREEN_SMALL, DECK_SCREEN_MEDIUM, DECK_SCREEN_LARGE } deck_screen_class_t;

typedef struct {
    int32_t width;
    int32_t height;
    bool round;
    deck_screen_class_t screen_class;
    bool usb_hid;          // board can act as a USB keyboard (capabilities.usb_hid)
    const char *app_name;  // from i18n/en.json "app.name"
} deck_ui_config_t;

// Builds the placeholder layout on `screen`: a tile grid for rectangular screens (5x3 on large, 3x2 or 4x3 on medium),
// a ring of tiles for round screens. Tiles show LVGL symbols only; real tiles come from the layout in Phase 3.
void deck_ui_build(lv_obj_t *screen, const deck_ui_config_t *cfg);

#ifdef __cplusplus
}
#endif
