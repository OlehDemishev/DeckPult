// Waveshare's I2C IO expander (a small MCU) on the ESP32-S3-Touch-LCD-7B. Register map from the vendor's
// io_extension.h (https://github.com/waveshareteam/ESP32-S3-Touch-LCD-7B): every write is [register, value].
//
// The output that selects USB or CAN (profile pin usb_can_select) must stay low, or the native USB lines go to the CAN
// transceiver and USB HID disappears. All output writes pass deck_expander_guard(), which clears that bit, and the
// output latch is written before the pins are switched to outputs so they never drive the chip's power-on value.
//
// The expander is a small processor, and what it was told last survives a reset of the ESP32. On 2026-12-22 the light of
// the 7B stayed dim or off and the touch reset dropped. Writes that follow each other at once get lost: in five
// self-tests 0, 2, 15, 6 and 7 of 20 rounds left wrong pins; with 10 ms between them none ever did. So writes keep
// the vendor's distance here, pin levels and PWM value are read back, and what does not match is written again.
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "hw_private.h"
#include "perf/perf.h"

namespace hw {
namespace {
namespace board = deckpult::board;

constexpr uint8_t kRegMode = 0x02;    // 1 bit per pin: 1 = output
constexpr uint8_t kRegOutput = 0x03;  // output levels
constexpr uint8_t kRegInput = 0x04;   // pin levels; the vendor reads this one
constexpr uint8_t kRegPwm = 0x05;     // backlight PWM duty, 0..255

static_assert((board::kExpanderInitialOutput & board::kExpanderForbiddenHigh) == 0,
              "io_expander.initial_output must keep usb_can_select low");

constexpr TickType_t kGap = pdMS_TO_TICKS(10);  // the vendor's delay after setting up the expander

i2c_master_dev_handle_t dev;
uint8_t output, pwm;
bool pwm_known;  // written since the start
bool given_up;  // the first check, at the start, decides whether the levels can be read; later: they stay wrong
TickType_t last_access;
bool levels_readable;  // the input register has shown the output levels at least once

void keep_distance() {
    TickType_t since = xTaskGetTickCount() - last_access;
    if (since <= kGap) vTaskDelay(kGap + 1 - since);
}

esp_err_t write_reg(uint8_t reg, uint8_t value) {
    keep_distance();
    const uint8_t buf[2] = {reg, value};
    esp_err_t err = i2c_master_transmit(dev, buf, sizeof(buf), kI2cTimeoutMs);
    last_access = xTaskGetTickCount();
    return err;
}

esp_err_t read_reg(uint8_t reg, uint8_t *value) {
    keep_distance();
    esp_err_t err = i2c_master_transmit_receive(dev, &reg, 1, value, 1, kI2cTimeoutMs);
    last_access = xTaskGetTickCount();
    return err;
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
    // It keeps its state over a reset of the ESP32: what was left there?
    uint8_t was_out = 0, was_pwm = 0;
    esp_err_t e1 = read_reg(kRegOutput, &was_out), e2 = read_reg(kRegPwm, &was_pwm);
    deck_log("expander: found outputs 0x%02X (%s), PWM %u (%s)", was_out, esp_err_to_name(e1), was_pwm, esp_err_to_name(e2));
    char what[64];
    snprintf(what, sizeof(what), "expander: write output latch at 0x%02X", board::kExpanderI2cAddress);
    HW_TRY(write_output(board::kExpanderInitialOutput), what);
    // Only the pins the profile names become outputs (the vendor sets all 8).
    HW_TRY(write_reg(kRegMode, board::kExpanderOutputMask), "expander: set output pins");
    // Write the levels again in case the expander ignored the latch while the pins were inputs.
    HW_TRY(write_output(board::kExpanderInitialOutput), "expander: write outputs");
    expander_check("start");
    deck_log("expander: outputs 0x%02X on pins 0x%02X, levels %s", output, board::kExpanderOutputMask,
             levels_readable ? "read back" : "cannot be read back");
    return ESP_OK;
}

esp_err_t expander_set(int bit, bool level) {
    uint8_t mask = static_cast<uint8_t>(1u << bit);
    return write_output(level ? output | mask : output & ~mask);
}

esp_err_t expander_set_pwm(uint8_t value) {
    esp_err_t err = write_reg(kRegPwm, value);
    if (err == ESP_OK) pwm = value, pwm_known = true;
    return err;
}

// Do the pins have the levels they were told? If not, everything is written again, at most `tries` times. True = right, or nothing to go by.
bool expander_check(const char *when, int tries) {
    if (given_up) return true;
    uint8_t in = 0, duty = 0;
    for (int i = 0; i <= tries; i++) {
        esp_err_t err = read_reg(kRegInput, &in);
        if (err == ESP_OK) err = read_reg(kRegPwm, &duty);
        if (err == ESP_OK && ((in ^ output) & board::kExpanderOutputMask) == 0 && (duty == pwm || !pwm_known)) {
            levels_readable = true;
            if (i) deck_log("expander: %s: right after %d repairs", when, i);
            return true;
        }
        if (i == 0) {
            deck_log("expander: %s: pins read 0x%02X, told 0x%02X on 0x%02X; PWM read %u, told %u (%s)", when, in, output,
                     board::kExpanderOutputMask, duty, pwm, esp_err_to_name(err));
        }
        if (i == tries) break;  // the last repair has been looked at too
        write_reg(kRegOutput, output);
        write_reg(kRegMode, board::kExpanderOutputMask);
        write_reg(kRegOutput, output);
        if (!pwm_known) continue;
        // With a change, in case the expander acts only on one.
        write_reg(kRegPwm, pwm ? pwm - 1 : 1);
        write_reg(kRegPwm, pwm);
    }
    if (!levels_readable) given_up = true;
    if (levels_readable) deck_log("ERROR: expander: %s: pins still wrong after %d repairs", when, tries);
    return !levels_readable;
}

void expander_poll() {
    static TickType_t last;
    static int wrong;
    if (given_up || !levels_readable || xTaskGetTickCount() - last < pdMS_TO_TICKS(5000)) return;
    last = xTaskGetTickCount();
    wrong = expander_check("running", 1) ? 0 : wrong + 1;  // one repair takes 60 ms of the UI's time
    if (wrong < 3) return;
    given_up = true;
    deck_log("ERROR: expander: the pins do not follow; no more checks");
}

#if DECKPULT_PERF
// Self-test: do writes without a distance go wrong, and which registers can be read? Ends with everything written again.
void expander_self_test() {
    uint8_t in = 0, out_reg = 0, pwm_reg = 0;
    esp_err_t e1 = read_reg(kRegOutput, &out_reg), e2 = read_reg(kRegPwm, &pwm_reg);
    deck_log("expander: self-test: output register told 0x%02X, read 0x%02X (%s); PWM told %u, read %u (%s)", output, out_reg,
             esp_err_to_name(e1), pwm, pwm_reg, esp_err_to_name(e2));
    expander_check("after reading registers");
    for (int close = 1; close >= 0; close--) {
        int wrong = 0, failed = 0, first = -1;
        for (int i = 0; i < 20; i++) {
            for (int k = 0; k < 3; k++) {  // as the backlight does it: PWM, outputs, PWM
                const uint8_t buf[2] = {k == 1 ? kRegOutput : kRegPwm, k == 1 ? output : static_cast<uint8_t>(k ? 0 : 1)};
                if (!close || k == 0) keep_distance();
                if (i2c_master_transmit(dev, buf, sizeof(buf), kI2cTimeoutMs) != ESP_OK) failed++;
                last_access = xTaskGetTickCount();
            }
            if (read_reg(kRegInput, &in) != ESP_OK) failed++;
            else if ((in ^ output) & board::kExpanderOutputMask) {
                if (first < 0) first = in;
                wrong++;
            }
        }
        deck_log("expander: self-test: writes %s: %d of 20 rounds with wrong pins (first read 0x%02X), %d transfers failed",
                 close ? "at once" : "10 ms apart", wrong, first < 0 ? output : first, failed);
        expander_check(close ? "after writes at once" : "after writes 10 ms apart");
    }
    write_reg(kRegPwm, pwm ? pwm - 1 : 1);
    write_reg(kRegPwm, pwm);
}
#endif

}  // namespace hw
