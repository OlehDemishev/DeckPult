// Touch: the chip driver (touch_<chip>.cpp) reads raw points; this file maps them to screen pixels and feeds LVGL.
#include <Arduino.h>
#include <driver/gpio.h>

#include "hw.h"
#include "hw_private.h"
#include "perf/perf.h"

namespace hw {
namespace {
namespace board = deckpult::board;

i2c_master_dev_handle_t dev;
deck_point_t last;
deck_touch_filter_t contact;
bool pressed;
uint32_t errors, last_error_log_ms;

// While a finger is down the pointer is read every 8 ms (the page follows it at 60 fps), otherwise every 16 ms.
constexpr uint32_t kReadMsDown = 8, kReadMsIdle = 16;
bool fast_reading;

void read_cb(lv_indev_t *indev, lv_indev_data_t *data) {
    deck_point_t raw;
    esp_err_t err = ESP_OK;
    TouchRead result = touch_chip_read(dev, &raw, &err);
#if DECKPULT_PERF
    {
        // Synthetic touch (perf builds): replaces what the chip said with a raw controller point, so it takes the
        // same deck_touch_map -> LVGL pointer rotation path as a real finger. 0 = the script is idle: real chip data.
        int32_t sx = 0, sy = 0;
        int s = perf_touch_script(lv_display_get_rotation(lv_display_get_default()), DECKPULT_SCREEN_WIDTH,
                                  DECKPULT_SCREEN_HEIGHT, &sx, &sy);
        if (s == 1) {
            raw = {sx, sy};
            result = TouchRead::kPressed;
        } else if (s == 2) {
            result = TouchRead::kReleased;
        }
    }
#endif
    bool touching = contact.down && !contact.lost;  // kNoData: as in the last report
    switch (result) {
        case TouchRead::kPressed:
#if DECKPULT_PERF
            {
                bool was_pressed = pressed;
                deck_point_t prev = last;
                last = deck_touch_map(raw, DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT, board::kTouchSwapXY,
                                      board::kTouchMirrorX, board::kTouchMirrorY);
                if (!was_pressed) perf_event(PERF_EV_TOUCH_PRESS);
                else if (last.x != prev.x || last.y != prev.y) perf_event(PERF_EV_TOUCH_MOVE);
            }
#else
            last = deck_touch_map(raw, DECKPULT_SCREEN_WIDTH, DECKPULT_SCREEN_HEIGHT, board::kTouchSwapXY,
                                  board::kTouchMirrorX, board::kTouchMirrorY);
#endif
            touching = true;
            break;
        case TouchRead::kReleased:
            touching = false;
            break;
        case TouchRead::kNoData:  // no new report yet: keep the last state
            break;
        case TouchRead::kError: {
            touching = false;
            errors++;
            uint32_t now = millis();
            if (errors == 1 || now - last_error_log_ms > 10000) {  // at most one line per 10 s
                deck_log("touch: %s read failed: %s (%lu errors so far)", kTouchChipName, esp_err_to_name(err),
                         (unsigned long)errors);
                last_error_log_ms = now;
            }
#if DECKPULT_EXPANDER_WAVESHARE_MCU
            // The chip's reset line hangs on the expander. If it was pulled, the chip is off or at its other address.
            static uint32_t failed_in_a_row, last_restart_ms, last_ms;
            failed_in_a_row = now - last_ms < 100 ? failed_in_a_row + 1 : 1;
            last_ms = now;
            if (failed_in_a_row >= 30 && now - last_restart_ms > 10000) {
                expander_check("touch does not answer");
                bool ok = touch_chip_init(dev) == ESP_OK;  // 400 ms
                deck_log("touch: %s started again: %s", kTouchChipName, ok ? "ok" : "still no answer");
                failed_in_a_row = 0;
                last_restart_ms = millis();
            }
#endif
            break;
        }
    }
    pressed = deck_touch_filter(&contact, touching, &last, millis());
    if (pressed != fast_reading) {
        fast_reading = pressed;
        lv_timer_set_period(lv_indev_get_read_timer(indev), pressed ? kReadMsDown : kReadMsIdle);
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
