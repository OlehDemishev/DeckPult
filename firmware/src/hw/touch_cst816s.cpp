// Hynitron CST816S / CST816D (single touch). Register layout and reset timing as in Espressif's
// esp_lcd_touch_cst816s (https://components.espressif.com/components/espressif/esp_lcd_touch_cst816s).
//
// The chip sleeps when nobody touches it and then does not answer on I2C: a failed read means "no touch", not an
// error. For the same reason there is no chip id check at start.
#include <Arduino.h>
#include <esp_log.h>

#include "hw_private.h"

namespace hw {

const char *const kTouchChipName = "CST816";

esp_err_t touch_chip_init(i2c_master_dev_handle_t) {
    HW_TRY(touch_reset_set(false), "CST816: assert reset");
    delay(200);
    HW_TRY(touch_reset_set(true), "CST816: release reset");
    delay(200);
    // ESP-IDF's I2C driver logs every NACK; while the chip sleeps that would be every poll.
    esp_log_level_set("i2c.master", ESP_LOG_NONE);
    deck_log("touch: CST816 reset done (no presence check: the chip only answers while touched)");
    return ESP_OK;
}

TouchRead touch_chip_read(i2c_master_dev_handle_t dev, deck_point_t *raw, esp_err_t *err) {
    uint8_t regs[5];
    *err = i2c_read_reg8(dev, 0x02, regs, sizeof(regs));
    if (*err == ESP_ERR_TIMEOUT) return TouchRead::kError;  // bus stuck, not a sleeping chip
    if (*err != ESP_OK) return TouchRead::kReleased;        // NACK: asleep, nobody touches it
    return deck_cst816_parse(regs, raw) ? TouchRead::kPressed : TouchRead::kReleased;
}

}  // namespace hw
