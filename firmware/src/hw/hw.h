// Hardware layer: display, touch and backlight for the board selected by the PlatformIO env. Every pin and timing
// comes from the generated deckpult_board.h (boards/<id>.json); scripts/board_profile.py compiles only the drivers this
// board needs. Functions return ESP_OK or log exactly what failed and return the error; none of them reboots.
#pragma once

#include <esp_err.h>
#include <lvgl.h>
#include <stdint.h>

#include "ui/deck_presenter.h"

namespace hw {

// I2C bus and IO expander (if the board has one), backlight off. Call first.
esp_err_t board_init();
// From loop(): checks what is behind the IO expander now and then.
void board_poll();

// Panel + LVGL display. The backlight stays off; it is switched on once display_frame_shown() is true.
esp_err_t display_init(lv_display_t **out);
// True once LVGL's first complete frame has reached the panel.
bool display_frame_shown();

// The page presenter (ui/deck_presenter.h), or nullptr on boards that cannot have one (no PSRAM frame buffer or no TE).
const deck_presenter_ops_t *display_presenter();

// Touch controller + LVGL pointer device on `display`. On failure the display keeps working without touch.
esp_err_t touch_init(lv_display_t *display);
const char *touch_chip_name();

// Backlight brightness 0..100 % (0 = off). False = the hardware did not take it.
bool backlight_set(uint8_t percent);

}  // namespace hw
