// マイク（ES7210 0x40）とスピーカー（AW88298。設定は cores3.cpp）で I2S0 を全二重で共有する。25 kHz。
// 線は MCLK=0 BCK=34 WS=33 DOUT=13 DIN=14。160 MHz ÷（25 kHz × 256）が割り切れるので、アンプの PLL が外れない（cores3.cpp の kOutRate）。
// フレームは 16 bit × 左右（アンプの 0x06 と合わせる。32 bit × 左右にしたら鳴らなかった）。スピーカーは左右に同じ音、ES7210 は左に MIC1・右に MIC2。
// スピーカーに送った音を参照にしてエコーを消す（esp-sr の AEC。16 kHz でしか動かない。CoreS3 の MIC3 には戻らないので、I2S が送り終えた DMA の中身を写す）:
//   25 kHz の MIC1・MIC2 の平均と参照 → 16 kHz → AEC → PSRAM の輪。だから喋りながらでも聞ける（Realtime の割り込み）。
//   1 秒鳴らしていなければ AEC を通さない（CPU を空ける）。読むタスクは顔（コア 0）と別のコア 1 で回す
// 読むタスクが輪にためるので、文字起こしの推論（1 秒分に約 0.5 秒）の間も音は落ちない
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "devices/devices.h"
#include "devices/pcm.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_aec.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

i2c_master_bus_handle_t cores3_i2c();   // devices/cores3.cpp

static const char *TAG = "dev";
static constexpr int kRate = 25000, kFrame = 250;   // 1 回に読むのは 10 ms
static constexpr uint8_t kGain = 3;                 // 9 dB。15 dB では大きい音（振幅 8000 の掃引）で割れ、0 dB では聞き取りが落ちた（tools/echo_probe.py）
static constexpr int kBoost = 14, kBoostPlay = 7;   // AEC の後で 14 倍（23 dB。合わせて M5Unified の 33 dB ほど）。鳴らしている間は半分（消し残りを小さく、割り込める大きさは残す）
static constexpr uint32_t kRing = 1u << 15;         // 16 kHz で約 2 秒
static constexpr int kSettle = 16000 / 5;           // 始めた直後の 0.2 秒は捨てる（大きな音が出て、話し始めと間違える）
EXT_RAM_BSS_ATTR static int16_t s_ring[kRing];
static volatile uint32_t s_head, s_tail;            // 書いたところ / 読んだところ（足し続けて、輪の大きさで割って使う）
static i2c_master_dev_handle_t s_es;
static i2s_chan_handle_t s_tx, s_rx;
static TaskHandle_t s_reader;
static volatile bool s_on;
static int s_skip;
static aec_handle_t *volatile s_aec;                // devices_aec が作る
static bool s_lent;                                 // AEC を作業領域から借りて作った
static int16_t *s_ain, *s_aref, *s_aout;            // AEC の 1 回分（16 kHz）
static int s_chunk, s_fill, s_still;              // AEC の 1 回分の数・たまった数・参照が無音だった数（16 kHz）
EXT_RAM_BSS_ATTR static PcmRef s_ref;              // スピーカーに送った音（25 kHz）
static float s_sq[3];                               // マイク・参照・AEC の後の音の大きさ（5 秒ごとにログへ）
static int s_clip;                                  // マイクが割れた数（同じく）
// 鳴らしている間の門。AEC の消し残りは参照の何倍か（r）を、話していないときに覚えておき、
// それより 4 倍以上大きいときだけ人の声として通す（消し残りがサーバーに届くと、自分の声に返事をくり返す）
static float s_r = 0.3f, s_g = 0.5f, s_prev;       // 消し残りの比・マイクに戻る比（エコーの経路）・前の 1 回分の参照の大きさ
static float s_top;                                 // マイク / エコーの見込み の最大（ログへ。割り込みの声の大きさを見る）
static int s_open, s_opens;                         // 門を開けておく残りの回数・開いた回数（ログへ）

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

// I2S0 を全二重で作る（1 回だけ。DMA は内蔵 RAM に置いたまま）。スピーカーの送り口を返す
// DMA が 1 つ送り終えたら、その中身（25 kHz）を参照にためる。聞いている間だけ。devices_play で写すと、DMA に
// どれだけたまっていたかで線に出る時刻とのずれが 0〜40 ms 変わり（tools/echo_probe.py で 10 ms 跳んだ）、AEC が崩れた。
// ここなら無音も含めて線に出た順になり、マイクとのずれが変わらない
static volatile int s_ovf, s_aec_us, s_drop;        // マイクの DMA があふれた数・AEC 1 回分の最長の時間（ログへ）・捨てられたフレームの数
static int s_lost, s_lag, s_aec_n;                  // 輪からあふれた数・たまった最大・AEC の回数（ログへ）
static int64_t s_aec_sum;                           // AEC にかかった時間の合計
// マイクの DMA があふれて捨てられた分だけ、参照も捨てる（捨てないと参照が遅れていき、AEC が崩れた。tools/echo_probe.py で 132 ms）
static bool overflow(i2s_chan_handle_t, i2s_event_data_t *e, void *) {
    s_ovf = s_ovf + 1;
    s_drop = s_drop + (int)(e->size / 4);
    return false;
}
static bool sent(i2s_chan_handle_t, i2s_event_data_t *e, void *) {
    if (s_on) pcm_ref_push(s_ref, (const int16_t *)e->dma_buf, (int)(e->size / 2));
    return false;
}

i2s_chan_handle_t audio_tx() {
    if (s_tx) return s_tx;
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    cc.dma_desc_num = kSpeakerQueue / kFrame;   // 40 ms。AEC の 1 回分（32 ms の音）に最長 31 ms かかり、ときどきあふれる（DMA は内蔵 RAM なので増やさず、参照を捨てて合わせる）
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
    i2s_event_callbacks_t cb = {};
    cb.on_sent = sent;
    i2s_event_callbacks_t rcb = {};
    rcb.on_recv_q_ovf = overflow;
    ESP_ERROR_CHECK(i2s_channel_register_event_callback(s_rx, &rcb, nullptr));
    ESP_ERROR_CHECK(i2s_channel_register_event_callback(s_tx, &cb, nullptr));
    ESP_ERROR_CHECK(i2s_channel_enable(s_tx));
    return s_tx;
}



void echo_capture(const int16_t *mic, const int16_t *ref, const int16_t *out, int gate, int n);   // devices/echo.cpp

// 16 kHz にした 1 つ分を AEC に通して輪に入れる（AEC がないか、1 秒鳴らしていなければ、そのまま）。そのあと kBoost 倍する
static void put(int16_t mic, int16_t ref) {
    const int16_t *out = &mic;
    int n = 1, boost = s_still < 16000 ? kBoostPlay : kBoost;
    s_sq[0] += (float)mic * mic, s_sq[1] += (float)ref * ref;
    s_still = ref ? 0 : s_still + 1;
    if (s_aec) {
        s_ain[s_fill] = mic, s_aref[s_fill] = ref;
        if (++s_fill < s_chunk) return;
        s_fill = 0;
        out = s_ain, n = s_chunk;
        bool shut = false;
        if (s_still < 16000) {
            int64_t t0 = esp_timer_get_time();
            aec_process(s_aec, s_ain, s_aref, s_aout), out = s_aout;
            int us = (int)(esp_timer_get_time() - t0);
            if (us > s_aec_us) s_aec_us = us;
            s_aec_sum += us, s_aec_n++;
            float so = 0, sr = 0, sm = 0;
            for (int i = 0; i < n; i++) so += (float)out[i] * out[i], sr += (float)s_aref[i] * s_aref[i], sm += (float)s_ain[i] * s_ain[i];
            float ro = sqrtf(so / n), rm = sqrtf(sm / n), rr = sqrtf(sr / n), ref = rr > s_prev ? rr : s_prev;   // 参照は先に進んでいるので、前の分も見る
            s_prev = rr;
            // マイクがエコーの見込み（経路の比 × 参照）の 1.7 倍を超えたときだけ人の声。参照を on_sent で写すようにしてからの
            // tools/echo_probe.py --talk では、エコーだけで最大 1.35 倍。4 倍では話しかけても一度も開かず、1.7 倍で声の 38 % が開いた（エコーだけでは 0 %）。
            // AEC の後の音で見ると、AEC が崩れた（返事を切った直後など）ときに開き、自分の声で返事を切り続けた
            float echo = s_g * ref;
            if (ref > 100 && rm / echo > s_top) s_top = rm / echo;
            if (rm > 1.7f * echo + 60) s_open = 12, s_opens++;   // 12 回は約 0.4 秒
            else if (s_open > 0) s_open--;
            else if (ref > 100) {
                s_r = 0.95f * s_r + 0.05f * (ro / ref > 2 ? 2 : ro / ref);
                s_g = 0.95f * s_g + 0.05f * (rm / ref > 2 ? 2 : rm / ref);
            }
            shut = s_open == 0;
        } else s_open = 0;
        echo_capture(s_ain, s_aref, out, s_still < 16000 ? s_open > 0 : 2, n);   // エコーの試し（devices/echo.cpp）で録っているとき
        if (shut) memset(s_aout, 0, n * sizeof *s_aout);
    }
    uint32_t h = s_head;
    for (int i = 0; i < n; i++) {
        int v = out[i] * boost > 32767 ? 32767 : out[i] * boost < -32768 ? -32768 : out[i] * boost;
        s_sq[2] += (float)v * v;
        if (s_skip > 0) s_skip--;
        else s_ring[h++ % kRing] = (int16_t)v;
    }
    s_head = h;
}


// 読むタスクは、マイクと参照を組にして輪に入れるだけにし、AEC は別のタスク（aec_task）でかける。
// 読むタスクで AEC をかけると、1 回分（32 ms の音）に最長 37 ms かかってマイクの DMA があふれ、参照とずれて AEC が崩れた
static constexpr uint32_t kPair = 1u << 14;         // 16 kHz で約 1 秒
EXT_RAM_BSS_ATTR static int16_t s_pm[kPair], s_pr[kPair];
static volatile uint32_t s_ph, s_pt;                // 書いたところ / 読んだところ
static TaskHandle_t s_aec_task;

static void aec_task(void *) {
    int frames = 0;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
        uint32_t t = s_pt, h = s_ph;
        if ((int)(h - t) > s_lag) s_lag = (int)(h - t);
        for (; t != h; t++, frames++) put(s_pm[t % kPair], s_pr[t % kPair]);
        s_pt = t;
        if (frames >= 5 * 16000) {   // エコーがどれだけ消えたかを確かめる
            ESP_LOGI(TAG, "mic: 大きさ マイク %.0f 参照 %.0f 消した後 %.0f 割れ %d 経路 %.2f 最大 %.1f 開いた %d あふれ %d/%d たまり %d AEC 平均 %d 最長 %d us",
                     sqrtf(s_sq[0] / frames), sqrtf(s_sq[1] / frames), sqrtf(s_sq[2] / frames), s_clip, s_g, s_top, s_opens, s_ovf, s_lost, s_lag,
                     s_aec_n ? (int)(s_aec_sum / s_aec_n) : 0, s_aec_us);
            s_ovf = 0;
            s_aec_us = 0;
            frames = 0, s_clip = 0, s_opens = 0, s_top = 0, s_lost = 0, s_lag = 0, s_aec_n = 0, s_aec_sum = 0, s_sq[0] = s_sq[1] = s_sq[2] = 0;
        }
    }
}

static void reader(void *) {
    EXT_RAM_BSS_ATTR static int16_t raw[2 * kFrame];
    EXT_RAM_BSS_ATTR static int16_t mic[kFrame], ref[kFrame], mic16[kFrame], ref16[kFrame];
    PcmDown25 dm, dr;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        pcm_down25_reset(dm), pcm_down25_reset(dr);
        while (s_on) {
            size_t got = 0;
            if (i2s_channel_read(s_rx, raw, sizeof raw, &got, pdMS_TO_TICKS(100)) != ESP_OK) continue;
            int n = (int)(got / 4);
            for (int i = 0; i < n; i++) {
                mic[i] = (int16_t)((raw[2 * i] + raw[2 * i + 1]) / 2);
                s_clip += abs(raw[2 * i]) > 32000 || abs(raw[2 * i + 1]) > 32000;
                ref[i] = pcm_ref_pop(s_ref);
            }
            for (int d = s_drop; d > 0; d--) {   // 割り込みが足した分を、読む側で捨てる（取り出すのはこのタスクだけにしておく）
                pcm_ref_pop(s_ref);
                s_drop = s_drop - 1;
            }
            int m = pcm_down25(dm, mic, n, mic16);
            pcm_down25(dr, ref, n, ref16);
            uint32_t h = s_ph;
            for (int i = 0; i < m; i++) {
                if (h - s_pt >= kPair) { s_lost++; continue; }   // AEC が 1 秒遅れたら、組のまま捨てる（ずれない）
                s_pm[h % kPair] = mic16[i], s_pr[h % kPair] = ref16[i], h++;
            }
            s_ph = h;
            xTaskNotifyGive(s_aec_task);
        }
    }
}

// AEC を作る・消す。作業領域（アリーナ、内蔵 RAM）が空いていれば、そこから借りて作る（Realtime は仕様で持ち主になる）。
// PSRAM に置くと 1 回分（32 ms の音）に平均 18〜23 ms かかり、AEC のタスクが追いつかなかった。マイクを止めてから消す
void devices_aec(bool on) {
    if (!on) {
        for (int i = 0; i < 20 && (s_on || s_pt != s_ph); i++) vTaskDelay(pdMS_TO_TICKS(10));
        if (!s_aec) return;
        aec_handle_t *a = s_aec;
        s_aec = nullptr;
        aec_destroy(a);
        if (s_lent) arena_return(), s_lent = false;
        return;
    }
    if (s_aec) return;
    aec_config_t c = {};
    c.mic_num = 1, c.ref_num = 1, c.out_num = 1, c.filter_length = 4, c.sample_rate = 16000;
    c.mode = AEC_MODE_FD_LOW_COST, c.nlp_level = AEC_NLP_LEVEL_NORMAL;   // AGGR では割り込みの声まで消えた（門が残りを止める）
    s_lent = arena_free();
    c.caps = s_lent ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM;   // 内蔵のふつうのヒープには入らない（esp-sr の中で落ちた）
    if (s_lent) arena_lend(true);
    aec_handle_t *a = aec_create_from_config(&c);
    if (s_lent) arena_lend(false);
    s_chunk = a ? aec_get_chunksize(a) : 0;
    if (!s_ain) {
        s_ain = (int16_t *)heap_caps_aligned_alloc(16, s_chunk * 2 + 16, MALLOC_CAP_SPIRAM);
        s_aref = (int16_t *)heap_caps_aligned_alloc(16, s_chunk * 2 + 16, MALLOC_CAP_SPIRAM);
        s_aout = (int16_t *)heap_caps_aligned_alloc(16, s_chunk * 2 + 16, MALLOC_CAP_SPIRAM);
    }
    if (!a || !s_ain || !s_aref || !s_aout) { ESP_LOGE(TAG, "AEC を作れない（エコーを消さずに聞く）"); return; }
    s_fill = 0;
    s_aec = a;
    ESP_LOGI(TAG, "AEC: %d サンプルずつ、%s、内蔵の空き %u B", s_chunk, s_lent ? "作業領域に" : "PSRAM に", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

bool devices_mic(bool on) {
    ESP_LOGI(TAG, "mic=%d", on);
    if (on == s_on) return true;
    if (!s_es) {
        i2c_device_config_t c = {};
        c.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        c.device_address = 0x40;
        c.scl_speed_hz = 400000;
        if (i2c_master_bus_add_device(cores3_i2c(), &c, &s_es) != ESP_OK) return false;
    }
    if (!on) {
        s_on = false;
        vTaskDelay(pdMS_TO_TICKS(120));   // 読むタスクが今の 1 回を終えるのを待つ
        es7210_off();
        i2s_channel_disable(s_rx);
        return true;
    }
    audio_tx();
    if (i2s_channel_enable(s_rx) != ESP_OK) return false;
    es7210_on();
    if (!s_reader) {
        xTaskCreatePinnedToCoreWithCaps(aec_task, "aec", 6144, nullptr, 6, &s_aec_task, 1, MALLOC_CAP_SPIRAM);
        xTaskCreatePinnedToCoreWithCaps(reader, "mic", 4096, nullptr, 7, &s_reader, 1, MALLOC_CAP_SPIRAM);
    }
    s_pt = s_ph;
    s_tail = s_head;
    s_skip = kSettle, s_fill = 0, s_still = 16000;
    pcm_ref_reset(s_ref);
    s_on = true;
    xTaskNotifyGive(s_reader);
    return true;
}

int devices_mic_read(int16_t *pcm, int n) {
    for (int waited = 0; s_on && s_head - s_tail < (uint32_t)n && waited < 10; waited++) vTaskDelay(pdMS_TO_TICKS(10));
    uint32_t have = s_head - s_tail;
    if (have > kRing) s_tail = s_head - kRing, have = kRing;   // 追いつけなかった分は捨てる
    int m = have < (uint32_t)n ? (int)have : n;
    for (int i = 0; i < m; i++) pcm[i] = s_ring[(s_tail + i) % kRing];
    s_tail += m;
    return m;
}

