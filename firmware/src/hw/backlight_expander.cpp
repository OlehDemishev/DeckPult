// Backlight through the IO expander: an enable output plus the expander's PWM register (Waveshare 7B).
#include "hw.h"
#include "hw_private.h"

namespace hw {
namespace board = deckpult::board;

static int applied = -1;  // percent

static bool apply(uint8_t percent) {
    if (percent == applied) return true;
    deck_expander_backlight_t bl = deck_backlight_expander(percent, board::kBacklightPwmInverted);
    bool level = bl.enable == board::kBacklightActiveHigh;
    bool was_on = applied > 0;
    applied = -1;
    if (expander_set_pwm(bl.pwm) != ESP_OK) return false;
    if (!bl.enable || !was_on) {
        if (expander_set(board::kBacklightExpanderBit, level) != ESP_OK) return false;
        // The PWM register cannot be checked, so with the light on it is written again, with a change (by 1 of 255, which
        // cannot be seen): a firmware that wrote nothing but 0 (full brightness) after a power-on left the screen black.
        if (bl.enable && (expander_set_pwm(bl.pwm ? bl.pwm - 1 : 1) != ESP_OK || expander_set_pwm(bl.pwm) != ESP_OK))
            return false;
        if (!expander_check(bl.enable ? "backlight on" : "backlight off")) return false;
    }
    applied = percent;
    return true;
}

esp_err_t backlight_init() { return apply(0) ? ESP_OK : ESP_FAIL; }

bool backlight_set(uint8_t percent) {
    // A second try writes everything again.
    if (apply(percent) || apply(percent)) return true;
    deck_log("ERROR: backlight: the expander does not follow (brightness %u %%)", percent);
    return false;
}

}  // namespace hw
