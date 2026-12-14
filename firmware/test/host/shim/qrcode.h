// PC のテストのための代わり（apps/ui.cpp）。QR コードは作らない
#pragma once
#include <stdint.h>
#include "esp_err.h"
typedef const uint8_t *esp_qrcode_handle_t;
typedef struct {
    void (*display_func)(esp_qrcode_handle_t);
    int max_qrcode_version, qrcode_ecc_level;
} esp_qrcode_config_t;
#define ESP_QRCODE_ECC_MED 1
static inline int esp_qrcode_generate(esp_qrcode_config_t *, const char *) { return ESP_OK; }
static inline int esp_qrcode_get_size(esp_qrcode_handle_t) { return 0; }
static inline bool esp_qrcode_get_module(esp_qrcode_handle_t, int, int) { return false; }
