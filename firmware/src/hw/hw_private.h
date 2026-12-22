// Shared between the files in src/hw. Not for the rest of the firmware (use hw.h).
#pragma once

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <stdint.h>

#include "deckpult_board.h"
#include "hw_logic.h"
#include "log.h"

// Runs `expr`; on failure logs "<what> failed: <error name>" and returns the error from the calling function.
#define HW_TRY(expr, what)                                                       \
    do {                                                                         \
        esp_err_t hw_err_ = (expr);                                              \
        if (hw_err_ != ESP_OK) {                                                 \
            deck_log("%s failed: %s", what, esp_err_to_name(hw_err_));           \
            return hw_err_;                                                      \
        }                                                                        \
    } while (0)

namespace hw {

constexpr int kI2cTimeoutMs = 50;

// One I2C master bus on the touch pins (board.i2c_*), created on first use; devices run at board.kI2cHz.
esp_err_t i2c_add_device(uint8_t address, i2c_master_dev_handle_t *out);
esp_err_t i2c_read_reg8(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *data, size_t len);
esp_err_t i2c_read_reg16(i2c_master_dev_handle_t dev, uint16_t reg, uint8_t *data, size_t len);  // big-endian reg

// IO expander (boards with io_expander in the profile).
esp_err_t expander_init();
esp_err_t expander_set(int bit, bool level);
esp_err_t expander_set_pwm(uint8_t value);
bool expander_check(const char *when, int tries = 5);  // reads the pin levels back and writes everything again if they are wrong
void expander_poll();                    // from loop(): the same check every 5 s
void expander_self_test();               // perf builds only

// Backlight driver (backlight_ledc.cpp or backlight_expander.cpp): starts dark.
esp_err_t backlight_init();

// Touch chip driver (touch_<chip>.cpp). touch.cpp owns the I2C device and the LVGL side.
enum class TouchRead { kNoData, kReleased, kPressed, kError };
extern const char *const kTouchChipName;
esp_err_t touch_chip_init(i2c_master_dev_handle_t dev);
TouchRead touch_chip_read(i2c_master_dev_handle_t dev, deck_point_t *raw, esp_err_t *err);
// Drives the touch reset line (a GPIO or an expander bit, per the profile).
esp_err_t touch_reset_set(bool level);
// Configures a GPIO pad as a plain GPIO in `mode` (output keeps the level set before).
esp_err_t gpio_mode(int pin, gpio_mode_t mode);

}  // namespace hw
