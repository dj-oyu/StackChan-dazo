// CoreS3。I2S0 の時計は共通。半二重で、録音中だけ RX と ES7210 を動かす。
#include "devices/devices.h"
#include "devices/audio_memory.h"
#include "devices/pcm.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

i2c_master_bus_handle_t cores3_i2c();
static constexpr int kRate = 25000, kFrame = 250, kGain = 3, kBoost = 14;
static constexpr uint32_t kRing = 1u << 15;
static_assert(kRing * sizeof(int16_t) <= sizeof audio_memory.input.ring);
static std::atomic<uint32_t> s_head;
static uint32_t s_tail;
static i2c_master_dev_handle_t s_es;
static i2s_chan_handle_t s_tx, s_rx;
static TaskHandle_t s_reader;

static void reg(uint8_t r, uint8_t v) {
    uint8_t b[2] = {r, v};
    i2c_master_transmit(s_es, b, sizeof b, 100);
}
static uint8_t get(uint8_t r) {
    uint8_t v = 0;
    i2c_master_transmit_receive(s_es, &r, 1, &v, 1, 100);
    return v;
}
static void set(uint8_t r, uint8_t mask, uint8_t v) { reg(r, (uint8_t)((get(r) & ~mask) | (v & mask))); }

// esp_codec_dev の es7210.c（Apache-2.0）の open → set_fs → enable を、ESP がマスター・16 bit・I2S（TDM なし）に絞って同じ順で書く。
// 分周は MCLK ÷ 256 のまま（既定値）なので、25 kHz でもそのまま動く
static void es7210_on() {
    reg(0x00, 0xff), reg(0x00, 0x41), reg(0x01, 0x3f), reg(0x09, 0x30), reg(0x0a, 0x30);   // リセット、状態の周期
    reg(0x23, 0x2a), reg(0x22, 0x0a), reg(0x20, 0x0a), reg(0x21, 0x2a);                     // ハイパスフィルター
    set(0x08, 0x01, 0x00);                                                                  // スレーブ
    reg(0x40, 0x43), reg(0x41, 0x70), reg(0x42, 0x70), reg(0x07, 0x20), reg(0x02, 0xc1);    // アナログ、マイクのバイアス 2.87 V
    for (int i = 0; i < 4; i++) set((uint8_t)(0x43 + i), 0x10, 0x00);
    reg(0x4b, 0xff), reg(0x4c, 0xff);
    set(0x01, 0x1f, 0x00), reg(0x4b, 0x00), reg(0x4c, 0x00);                                // MIC1〜MIC4 の電源と時計
    set(0x43, 0x1f, 0x10 | kGain), set(0x44, 0x1f, 0x10 | kGain), set(0x45, 0x1f, 0x10 | kGain);
    reg(0x12, 0x00);                                                                        // TDM なし（線 1 本に左 MIC1・右 MIC2）
    uint8_t clocks = get(0x01);
    reg(0x11, (uint8_t)((get(0x11) & 0x1c) | 0x60));                                        // 16 bit、I2S
    reg(0x01, clocks), reg(0x06, 0x00), reg(0x40, 0x43);
    for (int i = 0; i < 4; i++) reg((uint8_t)(0x47 + i), 0x08);
    reg(0x40, 0x43), reg(0x00, 0x71), reg(0x00, 0x41);
}
static void es7210_off() {
    for (int i = 0; i < 6; i++) reg((uint8_t)(0x47 + i), 0xff);
    reg(0x40, 0xc0), reg(0x01, 0x7f), reg(0x06, 0x07);
}

i2s_chan_handle_t audio_tx() {
    if (s_tx) return s_tx;
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.dma_desc_num = kSpeakerQueue / kFrame;
    cc.dma_frame_num = kFrame;
    cc.auto_clear = true;   // 送るものがないあいだは無音
    ESP_ERROR_CHECK(i2s_new_channel(&cc, &s_tx, &s_rx));
    i2s_std_config_t sc = {};
    sc.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG((uint32_t)kRate);
    sc.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    sc.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
    sc.slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;               // 左右に同じ音
    sc.gpio_cfg.mclk = GPIO_NUM_0;
    sc.gpio_cfg.bclk = GPIO_NUM_34;
    sc.gpio_cfg.ws = GPIO_NUM_33;
    sc.gpio_cfg.dout = GPIO_NUM_13;
    sc.gpio_cfg.din = GPIO_NUM_14;
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_tx, &sc));
    sc.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_rx, &sc));
    ESP_ERROR_CHECK(i2s_channel_enable(s_tx));
    return s_tx;
}

static void reader(void *) {
    EXT_RAM_BSS_ATTR static int16_t raw[2 * kFrame], mic16[kFrame];
    PcmDown25 dm;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        pcm_down25_reset(dm);
        int skip = 16000 / 5;   // ES7210 の起動直後の 0.2 秒は捨てる
        while (audio_gate.reading()) {
            size_t got = 0;
            if (i2s_channel_read(s_rx, raw, sizeof raw, &got, 100) != ESP_OK) continue;
            int n = (int)(got / 4);
            for (int i = 0; i < n; i++) raw[i] = (int16_t)((raw[2*i] + raw[2*i+1]) / 2);
            int count = pcm_down25(dm, raw, n, mic16);
            uint32_t h = s_head;
            for (int i = 0; i < count; ++i) {
                if (skip) { --skip; continue; }
                int v = mic16[i] * kBoost;
                audio_memory.input.ring[h++ % kRing] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
            }
            s_head = h;
        }
        audio_gate.drained();
    }
}

bool devices_mic(bool on) {
    ESP_LOGI("dev", "mic=%d", on);
    if (on == audio_gate.reading()) return true;
    if (!s_es) {
        i2c_device_config_t c = {};
        c.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        c.device_address = 0x40;
        c.scl_speed_hz = 400000;
        if (i2c_master_bus_add_device(cores3_i2c(), &c, &s_es) != ESP_OK) return false;
    }
    if (!on) {
        audio_gate.stop();
        while (!audio_gate.idle()) vTaskDelay(1);
        es7210_off();
        return i2s_channel_disable(s_rx) == ESP_OK;
    }
    audio_tx();
    if (!s_reader && xTaskCreatePinnedToCoreWithCaps(reader, "mic", 4096, nullptr, 7, &s_reader, 1, MALLOC_CAP_SPIRAM) != pdPASS) return false;
    if (i2s_channel_enable(s_rx) != ESP_OK) return false;
    es7210_on();
    s_tail = s_head;
    audio_gate.start();
    xTaskNotifyGive(s_reader);
    return true;
}

int devices_mic_read(int16_t *pcm, int n) {
    for (int waited = 0; audio_gate.reading() && s_head - s_tail < (uint32_t)n && waited < 10; waited++) vTaskDelay(pdMS_TO_TICKS(10));
    uint32_t have = s_head - s_tail;
    if (have > kRing) s_tail = s_head - kRing, have = kRing;   // 追いつけなかった分は捨てる
    int m = have < (uint32_t)n ? (int)have : n;
    for (int i = 0; i < m; i++) pcm[i] = audio_memory.input.ring[(s_tail + i) % kRing];
    s_tail += m;
    return m;
}

