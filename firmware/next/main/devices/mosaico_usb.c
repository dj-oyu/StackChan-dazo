// The DTR/RTS recognition follows ESP-Iris (esp-mosaico-utils, Apache-2.0).

// USB の CDC のコンソール（devices/mosaico.cpp が使う）。esp-mosaico の hw_kit/usb_console.c に、受け取りを足したもの

#include <stdint.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_rom_crc.h"
#include "soc/lp_system_reg.h"
#include "soc/soc.h"
#include "tinyusb.h"
#include "tinyusb_cdc_acm.h"
#include "tinyusb_console.h"
#include "tinyusb_default_config.h"
#include "tusb.h"
#include "device/usbd_pvt.h"   // usbd_defer_func: USB のタスクで呼んでもらう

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
    // About half the time the ROM then never shows up on USB: the board vanishes
    // until a power cycle, which brings it up in download mode (the request
    // survived, the USB did not). Tried and no better: clearing the ROM's USB
    // persist flags, stopping Wi-Fi first, an RTC-watchdog system reset (same
    // failure), and an RTC reset (clears the request: boots the app).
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

static StreamBufferHandle_t s_rx;   // 受け取った字（16 KB、PSRAM）
static volatile bool s_pump_pending;

// TinyUSB から s_rx に移す。TinyUSB の読み出しは受け口（OUT）を開け直すので、USB のタスクの中でだけ呼ぶ
// （別のタスクから読むと、開け直しが USB のタスクとぶつかって受け取りが止まった。11 KB、512 バイトで止まった）。
// s_rx がいっぱいなら残りは TinyUSB に置いたまま受け口を閉じ、PC の書き込みを待たせる。空いたら読む側が pump を頼む
static void pump(void *arg)
{
    (void)arg;
    s_pump_pending = false;
    uint8_t buf[64];
    for (;;) {
        size_t room = xStreamBufferSpacesAvailable(s_rx);
        uint32_t n = tud_cdc_n_read(TINYUSB_CDC_ACM_0, buf, room < sizeof buf ? room : sizeof buf);   // 空でも呼べば開け直す
        if (!n) break;
        xStreamBufferSend(s_rx, buf, n, 0);
    }
}

static void rx_cb(int itf, cdcacm_event_t *e)
{
    (void)itf, (void)e;
    pump(NULL);
}

// 読んで空きができたら、TinyUSB に残っている分を USB のタスクに移してもらう
static void refill(void)
{
    if (!s_pump_pending && tud_cdc_n_available(TINYUSB_CDC_ACM_0) && xStreamBufferSpacesAvailable(s_rx) >= 4096) {
        s_pump_pending = true;
        usbd_defer_func(pump, NULL, false);
    }
}

int mosaico_usb_read(uint8_t *c, int timeout_ms)
{
    if (!s_rx) {
        vTaskDelay(pdMS_TO_TICKS(timeout_ms));
        return 0;
    }
    int got = xStreamBufferReceive(s_rx, c, 1, pdMS_TO_TICKS(timeout_ms)) == 1;
    refill();
    return got;
}

/* ---------- raw bytes from the PC (next/mosaico_usb_send.py): flash writes and test audio ---------- */

// n バイトをそのまま受け取る（1 行のコマンドのあとに呼ぶ）。届かない間が idle_ms 続けば、そこまでで返す（返すのは受け取ったバイト数）
size_t mosaico_usb_recv(uint8_t *buf, size_t n, int idle_ms)
{
    size_t got = 0;
    while (got < n) {
        refill();
        size_t k = xStreamBufferReceive(s_rx, buf + got, n - got, pdMS_TO_TICKS(idle_ms));
        if (!k) break;
        got += k;
    }
    refill();
    return got;
}

// USB から flash に書く（flash <番地> <バイト数>）。ダウンロードモードに入らずに、アプリもデータも書き換える。
// アプリは PSRAM から動いている（CONFIG_SPIRAM_XIP_FROM_PSRAM）ので、動いているアプリの区画も書ける
// （sdkconfig.defaults.mosaico の SPI_FLASH_DANGEROUS_WRITE_ALLOWED）。書いたあとに読み直した CRC32 を返し、PC が比べる。
// 書き終わったら reboot で新しいアプリが動く。ブートローダーと区画表（0x20000 より前）は書かない
void mosaico_usb_flash(uint32_t addr, uint32_t size)
{
    enum { kBlock = 4096 };
    uint32_t chip = 0;
    esp_flash_get_size(NULL, &chip);
    uint8_t *blk = heap_caps_malloc(kBlock, MALLOC_CAP_INTERNAL);
    if (addr < 0x20000 || addr % kBlock || !size || addr + size > chip || !blk) {
        printf("flash: bad %08lx %lu\n", (unsigned long)addr, (unsigned long)size);
        free(blk);
        return;
    }
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = esp_flash_erase_region(NULL, addr, (size + kBlock - 1) / kBlock * kBlock);
    printf("flash: ready (erase %d ms)\n", (int)((esp_timer_get_time() - t0) / 1000));
    fflush(stdout);
    uint32_t done = 0, crc = 0;
    while (!err && done < size) {
        size_t want = size - done < kBlock ? size - done : kBlock;
        if (mosaico_usb_recv(blk, want, 5000) != want) {
            err = ESP_ERR_TIMEOUT;
            break;
        }
        err = esp_flash_write(NULL, blk, addr + done, want);
        if (!err) err = esp_flash_read(NULL, blk, addr + done, want);
        crc = esp_rom_crc32_le(crc, blk, want);
        done += want;
    }
    free(blk);
    printf("flash: %s %lu crc %08lx in %d ms\n", err ? esp_err_to_name(err) : "done", (unsigned long)done, (unsigned long)crc,
           (int)((esp_timer_get_time() - t0) / 1000));
    fflush(stdout);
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
    s_rx = xStreamBufferCreateWithCaps(16384, 1, MALLOC_CAP_SPIRAM);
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
