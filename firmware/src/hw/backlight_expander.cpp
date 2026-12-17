// Backlight through the IO expander: an enable output plus the expander's PWM register (Waveshare 7B).
#include "hw.h"
#include "hw_private.h"

namespace hw {
namespace board = deckpult::board;

static bool apply(uint8_t percent) {
    deck_expander_backlight_t bl = deck_backlight_expander(percent, board::kBacklightPwmInverted);
    bool level = bl.enable == board::kBacklightActiveHigh;
    return expander_set_pwm(bl.pwm) == ESP_OK && expander_set(board::kBacklightExpanderBit, level) == ESP_OK;
}

esp_err_t backlight_init() { return apply(0) ? ESP_OK : ESP_FAIL; }

void backlight_set(uint8_t percent) {
    if (!apply(percent)) deck_log("backlight: expander write failed (brightness %u %%)", percent);
}

}  // namespace hw
