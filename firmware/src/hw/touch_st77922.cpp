// Touch built into the ST77922 (I2C, 16-bit register addresses). Registers, record format and reset timing from the
// ES3C35P board support in xiaozhi-esp32 (MIT, Copyright (c) 2025 Shenzhen Xinzhi Future Technology Co., Ltd. and
// Project Contributors): https://github.com/78/xiaozhi-esp32/blob/cb1fe58a06c0000f9b8f739c82044e8e83819c63/main/
// boards/quandong/esp32-s3-qspi-3.5/esp32-s3-qspi-3.5.cc
#include <Arduino.h>

#include "hw_private.h"

namespace hw {
namespace {
namespace board = deckpult::board;

constexpr uint16_t kRegMaxTouches = 0x0009;
constexpr uint16_t kRegInfo = 0x0010;    // bit 3: touch data present
constexpr uint16_t kRegPoint0 = 0x0014;  // 7 bytes per point
constexpr int kRecordBytes = 7;

int max_points = 1;

}  // namespace

const char *const kTouchChipName = "ST77922";

esp_err_t touch_chip_init(i2c_master_dev_handle_t dev) {
    HW_TRY(touch_reset_set(false), "ST77922 touch: assert reset");
    delay(10);
    HW_TRY(touch_reset_set(true), "ST77922 touch: release reset");
    delay(100);

    uint8_t reported = 0;
    char what[64];
    snprintf(what, sizeof(what), "ST77922 touch: read max points at I2C 0x%02X", board::kTouchI2cAddress);
    HW_TRY(i2c_read_reg16(dev, kRegMaxTouches, &reported, 1), what);
    // The chip says how many points it reports; the profile's touch.points caps it.
    max_points = reported >= 1 && reported <= board::kTouchPoints ? reported : board::kTouchPoints;
    deck_log("touch: ST77922 reports %u points, reading %d", reported, max_points);
    return ESP_OK;
}

TouchRead touch_chip_read(i2c_master_dev_handle_t dev, deck_point_t *raw, esp_err_t *err) {
    uint8_t info;
    if ((*err = i2c_read_reg16(dev, kRegInfo, &info, 1)) != ESP_OK) return TouchRead::kError;
    if (!(info & 0x08)) return TouchRead::kReleased;
    uint8_t records[kRecordBytes * 10];
    *err = i2c_read_reg16(dev, kRegPoint0, records, kRecordBytes * max_points);
    if (*err != ESP_OK) return TouchRead::kError;
    return deck_st77922_parse(info, records, max_points, raw) ? TouchRead::kPressed : TouchRead::kReleased;
}

}  // namespace hw
