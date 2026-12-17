// Goodix GT911. Registers and the reset sequence follow Waveshare's ESP32-S3-Touch-LCD-7B examples
// (rgb_lcd_port.c, gt911.cpp; https://github.com/waveshareteam/ESP32-S3-Touch-LCD-7B), which derive from Espressif's
// esp_lcd_touch_gt911.
#include <Arduino.h>
#include <driver/gpio.h>

#include "hw_private.h"

namespace hw {
namespace {
namespace board = deckpult::board;

constexpr uint16_t kRegProductId = 0x8140;  // 4 ASCII bytes, "911\0"
constexpr uint16_t kRegStatus = 0x814E;     // bit 7: data ready, bits 0-3: point count
constexpr uint16_t kRegPoint0 = 0x814F;     // 8 bytes per point

esp_err_t clear_status(i2c_master_dev_handle_t dev) {
    const uint8_t buf[3] = {kRegStatus >> 8, kRegStatus & 0xFF, 0};
    return i2c_master_transmit(dev, buf, sizeof(buf), kI2cTimeoutMs);
}

}  // namespace

const char *const kTouchChipName = "GT911";

esp_err_t touch_chip_init(i2c_master_dev_handle_t dev) {
    // Reset with INT held low while reset is released: selects I2C address 0x5D. Same steps and delays as the vendor.
    gpio_num_t irq = static_cast<gpio_num_t>(board::kTouchIrq);
    HW_TRY(gpio_mode(irq, GPIO_MODE_INPUT_OUTPUT), "GT911: INT pin as output");
    HW_TRY(touch_reset_set(false), "GT911: assert reset");
    delay(100);
    gpio_set_level(irq, 0);
    delay(100);
    HW_TRY(touch_reset_set(true), "GT911: release reset");
    delay(200);
    gpio_mode(irq, GPIO_MODE_INPUT);  // INT belongs to the GT911 again (unused: the driver polls)

    char id[5] = {};
    char what[64];
    snprintf(what, sizeof(what), "GT911: read product id at I2C 0x%02X", board::kTouchI2cAddress);
    HW_TRY(i2c_read_reg16(dev, kRegProductId, reinterpret_cast<uint8_t *>(id), 4), what);
    deck_log("touch: GT911 product id \"%s\"", id);
    return ESP_OK;
}

TouchRead touch_chip_read(i2c_master_dev_handle_t dev, deck_point_t *raw, esp_err_t *err) {
    uint8_t status;
    if ((*err = i2c_read_reg16(dev, kRegStatus, &status, 1)) != ESP_OK) return TouchRead::kError;
    int count = deck_gt911_point_count(status, board::kTouchPoints);
    if (count < 0) {
        if (status & 0x80) clear_status(dev);  // ready but invalid: drop it
        return TouchRead::kNoData;
    }
    TouchRead result = TouchRead::kReleased;
    if (count > 0) {
        uint8_t record[8];  // LVGL's pointer uses the first point only
        if ((*err = i2c_read_reg16(dev, kRegPoint0, record, sizeof(record))) != ESP_OK) return TouchRead::kError;
        deck_gt911_point(record, raw);
        result = TouchRead::kPressed;
    }
    if ((*err = clear_status(dev)) != ESP_OK) return TouchRead::kError;
    return result;
}

}  // namespace hw
