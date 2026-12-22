// Backlight on a GPIO driven by LEDC PWM.
#include <Arduino.h>

#include "hw.h"
#include "hw_private.h"

namespace hw {
namespace {
namespace board = deckpult::board;

// Firmware defaults, not board data: 5 kHz / 10 bit is what the Guition BSP uses for the ESP32-2424S012 backlight.
constexpr uint32_t kPwmHz = 5000;
constexpr uint8_t kPwmBits = 10;
constexpr uint32_t kMaxDuty = (1u << kPwmBits) - 1;
// pwm_inverted flips the duty on top of the enable polarity.
constexpr bool kHighIsOn = board::kBacklightActiveHigh != board::kBacklightPwmInverted;

}  // namespace

esp_err_t backlight_init() {
    if (!ledcAttach(board::kBacklightGpio, kPwmHz, kPwmBits)) {
        deck_log("backlight: LEDC on GPIO %d failed", board::kBacklightGpio);
        return ESP_FAIL;
    }
    ledcWrite(board::kBacklightGpio, deck_backlight_ledc_duty(0, kMaxDuty, kHighIsOn));
    return ESP_OK;
}

bool backlight_set(uint8_t percent) {
    return ledcWrite(board::kBacklightGpio, deck_backlight_ledc_duty(percent, kMaxDuty, kHighIsOn));
}

}  // namespace hw
