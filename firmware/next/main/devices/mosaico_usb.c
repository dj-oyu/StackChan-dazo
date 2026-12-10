// The DTR/RTS recognition follows ESP-Iris (esp-mosaico-utils, Apache-2.0).

// USB の CDC のコンソール（devices/mosaico.cpp が使う）。esp-mosaico の hw_kit/usb_console.c に、受け取りを足したもの

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "esp_attr.h"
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

// USB のタスクに pump を頼む。空読みでも受け口を開け直すので、開け損ねて止まっていても動き出す
static void kick(void)
{
    if (!s_pump_pending) {
        s_pump_pending = true;
        usbd_defer_func(pump, NULL, false);
    }
}

// 読んで空きができたら、TinyUSB に残っている分を移してもらう
static void refill(void)
{
    if (tud_cdc_n_available(TINYUSB_CDC_ACM_0) && xStreamBufferSpacesAvailable(s_rx) >= 4096) kick();
}

int mosaico_usb_read(uint8_t *c, int timeout_ms)
{
    static int idle;
    if (!s_rx) {
        vTaskDelay(pdMS_TO_TICKS(timeout_ms));
        return 0;
    }
    int got = xStreamBufferReceive(s_rx, c, 1, pdMS_TO_TICKS(timeout_ms)) == 1;
    refill();
    if (!got && ++idle % 25 == 0) kick();   // 何も届かない間も、ときどき受け口を開け直す
    return got;
}

/* ---------- raw bytes from the PC (next/mosaico_usb_send.py): flash writes and test audio ---------- */

// n バイトをそのまま受け取る（1 行のコマンドのあとに呼ぶ）。届かない間が idle_ms 続けば、そこまでで返す（返すのは受け取ったバイト数）。
// 呼ぶのはメインのループ（優先度 1）なので、受け取る間だけ優先度を上げる（起動して 1 分ほどは Wi-Fi や TLS に負けて、11 KB/s しか受け取れなかった）
size_t mosaico_usb_recv(uint8_t *buf, size_t n, int idle_ms)
{
    UBaseType_t prio = uxTaskPriorityGet(NULL);
    if (prio < 10) vTaskPrioritySet(NULL, 10);
    size_t got = 0;
    for (int idle = 0; got < n && idle < idle_ms;) {
        refill();
        size_t k = xStreamBufferReceive(s_rx, buf + got, n - got, pdMS_TO_TICKS(100));
        got += k;
        idle = k ? 0 : idle + 100;
        if (!k) kick();
    }
    refill();
    vTaskPrioritySet(NULL, prio);
    return got;
}

// USB から flash に書く（flash <番地> <バイト数> <CRC32>）。ダウンロードモードに入らずに、アプリもデータも書き換える。
// アプリは PSRAM から動いている（CONFIG_SPIRAM_XIP_FROM_PSRAM）ので、動いているアプリの区画も書ける
// （sdkconfig.defaults.mosaico の SPI_FLASH_DANGEROUS_WRITE_ALLOWED）。
// 先に全部を PSRAM に受け取り、CRC32 が合ってから消して書く（途中で受け取りが止まると、消したアプリの区画が壊れて起動しなくなった）。
// 書いたあとに読み直した CRC32 を返し、PC が比べる。書き終わったら reboot で新しいアプリが動く。0x20000 より前は書かない。
// 64 KiB ずつ消して書き、256 KiB ごとに進みを出す。書いている番地は再起動しても消えない RAM に残し、次の flash で
// 「どこで止まったか・なぜ再起動したか」を出す（アプリの区画を書く途中で止まって USB から消え、手がかりがなかった）
static __NOINIT_ATTR uint32_t s_trace[2];   // { kTraceMagic, 書いていた番地 }
enum { kTraceMagic = 0x464c5348 };

static void mosaico_usb_flash(uint32_t addr, uint32_t size, uint32_t want)
{
    enum { kBlock = 4096, kStep = 65536 };
    if (s_trace[0] == kTraceMagic) printf("flash: last write stopped at %08lx (reset %d)\n", (unsigned long)s_trace[1], (int)esp_reset_reason());
    s_trace[0] = 0;
    uint32_t chip = 0;
    esp_flash_get_size(NULL, &chip);
    uint8_t *blk = heap_caps_malloc(kBlock, MALLOC_CAP_INTERNAL);
    uint8_t *img = size ? heap_caps_malloc(size, MALLOC_CAP_SPIRAM) : NULL;
    int64_t t0 = esp_timer_get_time();
    size_t got = 0;
    uint32_t crc = 0;
    if (addr < 0x20000 || addr % kBlock || addr + size > chip || !blk || !img) {
        printf("flash: bad %08lx %lu\n", (unsigned long)addr, (unsigned long)size);
    } else {
        printf("flash: ready (last reset %d)\n", (int)esp_reset_reason()), fflush(stdout);
        got = mosaico_usb_recv(img, size, 5000);
        crc = esp_rom_crc32_le(0, img, got);
        printf("flash: received %u of %lu crc %08lx in %d ms\n", (unsigned)got, (unsigned long)size, (unsigned long)crc, (int)((esp_timer_get_time() - t0) / 1000));
    }
    if (size && got == size && crc == want) {
        esp_err_t err = ESP_OK;
        uint32_t done = 0;
        for (crc = 0; !err && done < size;) {
            s_trace[1] = addr + done, s_trace[0] = kTraceMagic;
            uint32_t step = size - done < kStep ? size - done : kStep;
            err = esp_flash_erase_region(NULL, addr + done, (step + kBlock - 1) / kBlock * kBlock);
            for (uint32_t end = done + step; !err && done < end; done += kBlock) {
                size_t k = end - done < kBlock ? end - done : kBlock;
                memcpy(blk, img + done, k);
                err = esp_flash_write(NULL, blk, addr + done, k);
                if (!err) err = esp_flash_read(NULL, blk, addr + done, k);
                crc = esp_rom_crc32_le(crc, blk, k);
            }
            if (done % (4 * kStep) == 0 || done >= size) printf("flash: at %lu KiB in %d ms\n", (unsigned long)(done >> 10), (int)((esp_timer_get_time() - t0) / 1000)), fflush(stdout);
            vTaskDelay(1);
        }
        s_trace[0] = 0;
        printf("flash: %s crc %08lx in %d ms\n", err ? esp_err_to_name(err) : "done", (unsigned long)crc, (int)((esp_timer_get_time() - t0) / 1000));
    }
    fflush(stdout);
    free(blk);
    free(img);
}

// flash の CRC32 を出す（crc <番地> <バイト数>）。USB の出力は詰まると行が落ちるので、PC は flash: done が届かなければこれで確かめる
static void mosaico_usb_crc(uint32_t addr, uint32_t size)
{
    uint8_t *blk = heap_caps_malloc(4096, MALLOC_CAP_INTERNAL);
    uint32_t crc = 0;
    esp_err_t err = blk ? ESP_OK : ESP_ERR_NO_MEM;
    for (uint32_t done = 0; !err && done < size; done += 4096) {
        size_t k = size - done < 4096 ? size - done : 4096;
        err = esp_flash_read(NULL, blk, addr + done, k);
        crc = esp_rom_crc32_le(crc, blk, k);
    }
    printf("crc: %08lx %lu %s %08lx\n", (unsigned long)addr, (unsigned long)size, err ? esp_err_to_name(err) : "ok", (unsigned long)crc);
    fflush(stdout);
    free(blk);
}

bool mosaico_usb_command(const char *line)
{
    unsigned long a, n, c;
    if (sscanf(line, "flash %lx %lu %lx", &a, &n, &c) == 3) return mosaico_usb_flash(a, n, c), true;
    if (sscanf(line, "crc %lx %lu", &a, &n) == 2) return mosaico_usb_crc(a, n), true;
    return false;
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
    // USB のタスクは core 1 で、既定の優先度 5 では聞き取り（8）・マイク（7）・Tailscale（5・7）に負け、送り受けが数秒止まった
    // （stt mic の行が 7〜15 秒遅れて届いた）。仕事は小さくイベントで動くので、それらより上にする
    cfg.task.priority = 10;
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
