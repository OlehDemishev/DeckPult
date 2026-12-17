// Touch: the chip driver (touch_<chip>.cpp) reads raw points; this file maps them to screen pixels and feeds LVGL.
#include <Arduino.h>
#include <driver/gpio.h>

#include "hw.h"
#include "hw_private.h"

namespace hw {
namespace {
namespace board = deckpult::board;

i2c_master_dev_handle_t dev;
deck_point_t last;
bool pressed;
uint32_t errors, last_error_log_ms;

void read_cb(lv_indev_t *, lv_indev_data_t *data) {
    deck_point_t raw;
    esp_err_t err = ESP_OK;
    switch (touch_chip_read(dev, &raw, &err)) {
        case TouchRead::kPressed:
            last = deck_touch_map(raw, DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT, board::kTouchSwapXY,
                                  board::kTouchMirrorX, board::kTouchMirrorY);
            pressed = true;
            break;
        case TouchRead::kReleased:
            pressed = false;
            break;
        case TouchRead::kNoData:  // no new report yet: keep the last state
            break;
        case TouchRead::kError: {
            pressed = false;
            errors++;
            uint32_t now = millis();
            if (errors == 1 || now - last_error_log_ms > 10000) {  // at most one line per 10 s
                deck_log("touch: %s read failed: %s (%lu errors so far)", kTouchChipName, esp_err_to_name(err),
                         (unsigned long)errors);
                last_error_log_ms = now;
            }
            break;
        }
    }
    data->point.x = last.x;
    data->point.y = last.y;
    data->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

}  // namespace

const char *touch_chip_name() { return kTouchChipName; }

esp_err_t gpio_mode(int pin, gpio_mode_t mode) {
    gpio_config_t cfg = {};  // also selects the GPIO function of the pad; no pulls, no interrupt
    cfg.pin_bit_mask = 1ULL << pin;
    cfg.mode = mode;
    return gpio_config(&cfg);
}

esp_err_t touch_reset_set(bool level) {
    if (board::kTouchRstGpio >= 0) {
        gpio_num_t pin = static_cast<gpio_num_t>(board::kTouchRstGpio);
        esp_err_t err = gpio_set_level(pin, level);  // level first, so the pin starts at the wanted level
        return err == ESP_OK ? gpio_mode(board::kTouchRstGpio, GPIO_MODE_OUTPUT) : err;
    }
#if DECKPULT_EXPANDER_WAVESHARE_MCU
    return expander_set(board::kTouchRstExpanderBit, level);
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t touch_init(lv_display_t *display) {
    char what[64];
    snprintf(what, sizeof(what), "touch: add %s at I2C 0x%02X", kTouchChipName, board::kTouchI2cAddress);
    HW_TRY(i2c_add_device(board::kTouchI2cAddress, &dev), what);
    HW_TRY(touch_chip_init(dev), "touch: init");
    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, read_cb);
    lv_indev_set_display(indev, display);
    return ESP_OK;
}

}  // namespace hw
