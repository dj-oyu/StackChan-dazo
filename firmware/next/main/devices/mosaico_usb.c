// The DTR/RTS recognition follows ESP-Iris (esp-mosaico-utils, Apache-2.0).

// USB の CDC のコンソール（devices/mosaico.cpp が使う）。esp-mosaico の hw_kit/usb_console.c に、受け取りを足したもの

#include <stdint.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "soc/lp_system_reg.h"
#include "soc/soc.h"
#include "tinyusb.h"
#include "tinyusb_cdc_acm.h"
#include "tinyusb_console.h"
#include "tinyusb_default_config.h"

static const char *TAG = "usb_console";

/* ---------- descriptors: look like the ROM downloader ---------- */

static const tusb_desc_device_t k_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = 0x303A,   // Espressif
    .idProduct = 0x0020,  // same as the S31 ROM downloader
    .bcdDevice = 0x0100,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

static char s_serial[18];  // "1C:29:04:D1:1E:4C", as the ROM reports it
static const char *s_strings[] = {
    (const char[]){0x09, 0x04},  // English
    "Espressif",
    "StackChan next",
    s_serial,
    "Console",
};

/* ---------- esptool reset -> ROM download mode ---------- */

// esptool holds DTR and RTS in opposite states one after the other (Classic
// and UnixTight reset). A terminal opening the port asserts both together,
// which is not a request.
typedef struct {
    unsigned line, armed;
    int64_t armed_at;
} seq_t;

static seq_t s_seq;
static volatile bool s_download;
static esp_timer_handle_t s_timer;

static bool seq_step(bool dtr, bool rts, int64_t now)
{
    const unsigned line = (dtr ? 1U : 0U) | (rts ? 2U : 0U);
    if (line == s_seq.line) return false;  // Windows repeats requests
    s_seq.line = line;
    if (line == 0) {
        s_seq.armed = 0;
    } else if (line != 3) {
        const int64_t held = now - s_seq.armed_at;
        if (s_seq.armed && s_seq.armed != line && held >= 40000 && held <= 1500000) {
            s_seq.armed = 0;
            return true;
        }
        s_seq.armed = line;
        s_seq.armed_at = now;
    }
    return false;
}

static void download_restart(void *arg)
{
    (void)arg;
    tinyusb_driver_uninstall();  // USB DMA quiet before the reset
    REG_SET_BIT(LP_SYSTEM_REG_SYS_CTRL_REG, LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT);
    esp_restart();
}

static void line_state_cb(int itf, cdcacm_event_t *e)
{
    (void)itf;
    const bool dtr = e->line_state_changed_data.dtr, rts = e->line_state_changed_data.rts;
    if (s_download) {
        // esptool lets go of both lines: restart now.
        if (!dtr && !rts) {
            esp_timer_stop(s_timer);
            esp_timer_start_once(s_timer, 50000);
        }
        return;
    }
    if (seq_step(dtr, rts, esp_timer_get_time())) {
        s_download = true;
        esp_timer_start_once(s_timer, 500000);
    }
}

/* ---------- what the host types: the console reads it one byte at a time ---------- */

static StreamBufferHandle_t s_rx;

static void rx_cb(int itf, cdcacm_event_t *e)
{
    (void)e;
    uint8_t buf[64];
    size_t n = 0;
    while (tinyusb_cdcacm_read(itf, buf, sizeof buf, &n) == ESP_OK && n > 0) xStreamBufferSend(s_rx, buf, n, 0);
}

int mosaico_usb_read(uint8_t *c, int timeout_ms)
{
    if (!s_rx) {
        vTaskDelay(pdMS_TO_TICKS(timeout_ms));
        return 0;
    }
    return xStreamBufferReceive(s_rx, c, 1, pdMS_TO_TICKS(timeout_ms)) == 1;
}

esp_err_t mosaico_usb_init(void)
{
    uint8_t mac[8];  // the S31's default MAC is an 8-byte EUI-64; the ROM shows the 6-byte factory MAC
    ESP_RETURN_ON_ERROR(esp_read_mac(mac, ESP_MAC_EFUSE_FACTORY), TAG, "mac");
    snprintf(s_serial, sizeof s_serial, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4],
             mac[5]);

    const esp_timer_create_args_t targs = {.callback = download_restart, .name = "usb_dl"};
    ESP_RETURN_ON_ERROR(esp_timer_create(&targs, &s_timer), TAG, "timer");

    tinyusb_config_t cfg = TINYUSB_DEFAULT_CONFIG();
    cfg.descriptor.device = &k_device;
    cfg.descriptor.string = s_strings;
    cfg.descriptor.string_count = sizeof(s_strings) / sizeof(s_strings[0]);
    s_rx = xStreamBufferCreate(1024, 1);
    ESP_RETURN_ON_FALSE(s_rx, ESP_ERR_NO_MEM, TAG, "rx buffer");
    ESP_RETURN_ON_ERROR(tinyusb_driver_install(&cfg), TAG, "tinyusb");

    const tinyusb_config_cdcacm_t acm = {
        .cdc_port = TINYUSB_CDC_ACM_0,
        .callback_rx = rx_cb,
        .callback_line_state_changed = line_state_cb,
    };
    ESP_RETURN_ON_ERROR(tinyusb_cdcacm_init(&acm), TAG, "cdc");
    ESP_RETURN_ON_ERROR(tinyusb_console_init(TINYUSB_CDC_ACM_0), TAG, "console");
    ESP_LOGI(TAG, "logs on USB CDC (serial %s)", s_serial);
    return ESP_OK;
}
