// Backlight through the IO expander: an enable output plus the expander's PWM register (Waveshare 7B).
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "hw.h"
#include "hw_private.h"

namespace hw {
namespace board = deckpult::board;

static bool is_on;

static bool apply(uint8_t percent) {
    deck_expander_backlight_t bl = deck_backlight_expander(percent, board::kBacklightPwmInverted);
    bool level = bl.enable == board::kBacklightActiveHigh;
    if (expander_set_pwm(bl.pwm) != ESP_OK || expander_set(board::kBacklightExpanderBit, level) != ESP_OK) return false;
    bool was_on = is_on;
    is_on = bl.enable;
    if (!bl.enable || was_on) return true;
    // The expander seems to act on its PWM register only when the value changes: a firmware that wrote nothing but 0
    // (full brightness) after a power-on left the screen black, on 2026-12-22. So the "dark" value that backlight_init()
    // writes is needed, and here the value changes once more with the light on (by 1 of 255, which cannot be seen).
    vTaskDelay(pdMS_TO_TICKS(10));
    if (expander_set_pwm(bl.pwm ? bl.pwm - 1 : 1) != ESP_OK) return false;
    vTaskDelay(pdMS_TO_TICKS(10));
    if (expander_set_pwm(bl.pwm) != ESP_OK) return false;
    expander_log_state("backlight switched on", bl.pwm);
    return true;
}

esp_err_t backlight_init() { return apply(0) ? ESP_OK : ESP_FAIL; }

void backlight_set(uint8_t percent) {
    if (!apply(percent)) deck_log("backlight: expander write failed (brightness %u %%)", percent);
}

}  // namespace hw
