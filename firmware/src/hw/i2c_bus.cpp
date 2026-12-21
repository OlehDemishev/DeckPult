#include "hw_private.h"

namespace hw {
namespace {
namespace board = deckpult::board;

i2c_master_bus_handle_t bus;

esp_err_t bus_get(i2c_master_bus_handle_t *out) {
    if (!bus) {
        i2c_master_bus_config_t cfg = {};
        cfg.i2c_port = -1;  // any free controller
        cfg.sda_io_num = static_cast<gpio_num_t>(board::kI2cSda);
        cfg.scl_io_num = static_cast<gpio_num_t>(board::kI2cScl);
        cfg.clk_source = I2C_CLK_SRC_DEFAULT;
        cfg.glitch_ignore_cnt = 7;
        cfg.flags.enable_internal_pullup = 1;
        HW_TRY(i2c_new_master_bus(&cfg, &bus), "I2C: bus init");
    }
    *out = bus;
    return ESP_OK;
}

}  // namespace

esp_err_t i2c_add_device(uint8_t address, i2c_master_dev_handle_t *out) {
    i2c_master_bus_handle_t b;
    esp_err_t err = bus_get(&b);
    if (err != ESP_OK) return err;
    i2c_device_config_t cfg = {};
    cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    cfg.device_address = address;
    cfg.scl_speed_hz = board::kI2cHz;
    return i2c_master_bus_add_device(b, &cfg, out);
}

esp_err_t i2c_read_reg8(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *data, size_t len) {
    return i2c_master_transmit_receive(dev, &reg, 1, data, len, kI2cTimeoutMs);
}

esp_err_t i2c_read_reg16(i2c_master_dev_handle_t dev, uint16_t reg, uint8_t *data, size_t len) {
    const uint8_t addr[2] = {static_cast<uint8_t>(reg >> 8), static_cast<uint8_t>(reg)};
    return i2c_master_transmit_receive(dev, addr, 2, data, len, kI2cTimeoutMs);
}

}  // namespace hw
