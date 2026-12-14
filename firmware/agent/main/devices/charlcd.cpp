// 外につなぐ文字の液晶（LCD1602 と I2C の基板 PCF8574）。PORT.A（SDA = G2、SCL = G1）。
// 上の段に名前を出し、下の段に返事の読みを電光掲示板のように流す（devices/marquee）。つないでいなければ何もしない。
// 基板の PCF8574 の足（よくある形）: P0 = RS、P1 = R/W（書くだけなので 0）、P2 = E、P3 = バックライト、P4〜P7 = D4〜D7
#include <initializer_list>
#include "devices/marquee.h"
#include "devices/devices.h"
#include "driver/i2c_master.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "charlcd";
static constexpr int kStepMs = 300;   // 1 字ずらす間隔。この種の液晶は応答が遅く、速いと字がにじむ
static constexpr uint8_t kRS = 0x01, kE = 0x04, kLight = 0x08;
static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_lcd;
EXT_RAM_BSS_ATTR static Marquee s_mq;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

// 4 ビットを 1 回送る。E を上げた形と下げた形を続けて書くと、下げたときに液晶が読む
static void nibble(uint8_t v, bool rs) {
    uint8_t b = (uint8_t)(v << 4) | kLight | (rs ? kRS : 0);
    uint8_t two[2] = {(uint8_t)(b | kE), b};
    i2c_master_transmit(s_lcd, two, 2, 50);
}
static void send(uint8_t v, bool rs) { nibble(v >> 4, rs), nibble(v & 15, rs); }

static void row(int r, const uint8_t *s) {
    send(r ? 0xC0 : 0x80, false);   // その段の左端へ
    for (int i = 0; i < kMarqueeCols; i++) send(s[i], true);
}

static void task(void *) {
    uint8_t win[kMarqueeCols];
    for (;;) {
        portENTER_CRITICAL(&s_mux);
        bool moved = marquee_step(s_mq, win);
        portEXIT_CRITICAL(&s_mux);
        if (moved) row(1, win);
        vTaskDelay(pdMS_TO_TICKS(kStepMs));
    }
}

void charlcd_init() {
    i2c_master_bus_config_t bc = {};
    bc.i2c_port = I2C_NUM_0;
    bc.sda_io_num = GPIO_NUM_2;
    bc.scl_io_num = GPIO_NUM_1;
    bc.clk_source = I2C_CLK_SRC_DEFAULT;
    bc.glitch_ignore_cnt = 7;
    bc.flags.enable_internal_pullup = true;   // 基板の 5V へのプルアップは外してもらう（ESP32-S3 の足は 5V に耐えない）
    if (i2c_new_master_bus(&bc, &s_bus) != ESP_OK) return;
    uint16_t addr = 0;
    for (uint16_t a : {0x27, 0x3F})   // PCF8574T と PCF8574AT の既定（A0〜A2 がつながっていない）
        if (i2c_master_probe(s_bus, a, 50) == ESP_OK) { addr = a; break; }
    if (!addr) {
        ESP_LOGI(TAG, "文字の液晶はつながっていない");
        i2c_del_master_bus(s_bus);
        return;
    }
    i2c_device_config_t c = {};
    c.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    c.device_address = addr;
    c.scl_speed_hz = 50000;   // 内蔵のプルアップは弱いので、ゆっくり
    if (i2c_master_bus_add_device(s_bus, &c, &s_lcd) != ESP_OK) return;
    // 8 ビットのつもりで 3 回、4 ビットに切り替え（HD44780 のデータシートの初期化の手順）
    vTaskDelay(pdMS_TO_TICKS(50));
    for (int ms : {5, 1, 1}) nibble(3, false), vTaskDelay(pdMS_TO_TICKS(ms));
    nibble(2, false);
    for (uint8_t cmd : {0x28, 0x0C, 0x06, 0x01}) send(cmd, false);   // 2 行・表示する・右へ進む・消す
    vTaskDelay(pdMS_TO_TICKS(2));
    static const uint8_t name[kMarqueeCols] = {0xBD, 0xC0, 0xAF, 0xB8, 0xC1, 0xAC, 0xDD, ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};   // ｽﾀｯｸﾁｬﾝ
    row(0, name);
    if (xTaskCreatePinnedToCoreWithCaps(task, "charlcd", 3072, nullptr, 2, nullptr, 0, MALLOC_CAP_SPIRAM) != pdPASS) s_lcd = nullptr;
    ESP_LOGI(TAG, "文字の液晶: 0x%02X", addr);
}

bool devices_marquee_on() { return s_lcd != nullptr; }

void devices_marquee(const char *utf8) {
    if (!s_lcd) return;
    portENTER_CRITICAL(&s_mux);
    bool ok = marquee_push(s_mq, utf8);
    portEXIT_CRITICAL(&s_mux);
    if (!ok) ESP_LOGW(TAG, "流しきれていないので足さない: %s", utf8);
}
