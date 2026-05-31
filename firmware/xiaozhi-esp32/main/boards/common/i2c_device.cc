#include "i2c_device.h"

#include <esp_log.h>
#include <cstring>

#define TAG "I2cDevice"


I2cDevice::I2cDevice(i2c_master_bus_handle_t i2c_bus, uint8_t addr) {
    i2c_device_config_t i2c_device_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 400 * 1000,
        .scl_wait_us = 0,
        .flags = {
            .disable_ack_check = 0,
        },
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(i2c_bus, &i2c_device_cfg, &i2c_device_));
    assert(i2c_device_ != NULL);
}

void I2cDevice::WriteReg(uint8_t reg, uint8_t value) {
    uint8_t buffer[2] = {reg, value};
    ESP_ERROR_CHECK(i2c_master_transmit(i2c_device_, buffer, 2, 100));
}

uint8_t I2cDevice::ReadReg(uint8_t reg) {
    uint8_t buffer[1] = {0};
    // A transient I2C error (bus contention under camera/inference load, an occasional NACK)
    // must NOT reboot the whole device via ESP_ERROR_CHECK. Periodic status polls (PMIC
    // power state, battery, touch) tolerate a rare stale/zero read far better than a panic.
    esp_err_t err = i2c_master_transmit_receive(i2c_device_, &reg, 1, buffer, 1, 100);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "ReadReg(0x%02x) failed: %s", reg, esp_err_to_name(err));
        return 0;
    }
    return buffer[0];
}

void I2cDevice::ReadRegs(uint8_t reg, uint8_t* buffer, size_t length) {
    // See ReadReg: tolerate transient I2C errors instead of aborting. Zero the buffer on
    // failure so callers get a defined value rather than stale/uninitialized garbage.
    esp_err_t err = i2c_master_transmit_receive(i2c_device_, &reg, 1, buffer, length, 100);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "ReadRegs(0x%02x, len=%u) failed: %s", reg, (unsigned)length, esp_err_to_name(err));
        if (buffer != nullptr && length > 0) {
            memset(buffer, 0, length);
        }
    }
}

esp_err_t I2cDevice::TryReadRegs(uint8_t reg, uint8_t* buffer, size_t length) {
    return i2c_master_transmit_receive(i2c_device_, &reg, 1, buffer, length, 100);
}
