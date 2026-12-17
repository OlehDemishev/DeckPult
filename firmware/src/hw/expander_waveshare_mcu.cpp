// Waveshare's I2C IO expander (a small MCU) on the ESP32-S3-Touch-LCD-7B. Register map from the vendor's
// io_extension.h (https://github.com/waveshareteam/ESP32-S3-Touch-LCD-7B): every write is [register, value].
//
// The output that selects USB or CAN (profile pin usb_can_select) must stay low, or the native USB lines go to the CAN
// transceiver and USB HID disappears. All output writes pass deck_expander_guard(), which clears that bit, and the
// output latch is written before the pins are switched to outputs so they never drive the chip's power-on value.
#include "hw_private.h"

namespace hw {
namespace {
namespace board = deckpult::board;

constexpr uint8_t kRegMode = 0x02;    // 1 bit per pin: 1 = output
constexpr uint8_t kRegOutput = 0x03;  // output levels
constexpr uint8_t kRegPwm = 0x05;     // backlight PWM duty, 0..255

static_assert((board::kExpanderInitialOutput & board::kExpanderForbiddenHigh) == 0,
              "io_expander.initial_output must keep usb_can_select low");

i2c_master_dev_handle_t dev;
uint8_t output;

esp_err_t write_reg(uint8_t reg, uint8_t value) {
    const uint8_t buf[2] = {reg, value};
    return i2c_master_transmit(dev, buf, sizeof(buf), kI2cTimeoutMs);
}

esp_err_t write_output(uint8_t requested) {
    uint8_t value = deck_expander_guard(requested, board::kExpanderForbiddenHigh);
    if (value != requested) {
        deck_log("expander: refused to set bits 0x%02X (USB/CAN select must stay low)",
                 requested & board::kExpanderForbiddenHigh);
    }
    esp_err_t err = write_reg(kRegOutput, value);
    if (err == ESP_OK) output = value;
    return err;
}

}  // namespace

esp_err_t expander_init() {
    HW_TRY(i2c_add_device(board::kExpanderI2cAddress, &dev), "expander: add I2C device");
    char what[64];
    snprintf(what, sizeof(what), "expander: write output latch at 0x%02X", board::kExpanderI2cAddress);
    HW_TRY(write_output(board::kExpanderInitialOutput), what);
    // Only the pins the profile names become outputs (the vendor sets all 8).
    HW_TRY(write_reg(kRegMode, board::kExpanderOutputMask), "expander: set output pins");
    // Write the levels again in case the expander ignored the latch while the pins were inputs.
    HW_TRY(write_output(board::kExpanderInitialOutput), "expander: write outputs");
    deck_log("expander: outputs 0x%02X on pins 0x%02X", output, board::kExpanderOutputMask);
    return ESP_OK;
}

esp_err_t expander_set(int bit, bool level) {
    uint8_t mask = static_cast<uint8_t>(1u << bit);
    return write_output(level ? output | mask : output & ~mask);
}

esp_err_t expander_set_pwm(uint8_t value) { return write_reg(kRegPwm, value); }

}  // namespace hw
