// エコーの試し（シリアルの echo / echo talk）。AEC の 1 回分ごとに、マイク・参照・AEC の後（門の前）・門（0 閉、1 開、2 鳴らしていない）を
// 録って base64 でシリアルに出す。PC の tools/echo_probe.py が解析する。マイクと AEC は devices/mic.cpp
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "devices/devices.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"

static const char *TAG = "echo";
static int16_t *s_em;                               // 4 つずつ（PSRAM、試すときだけ取る）
static int s_elen;                                  // 録る数
static volatile int s_en = -1;                      // 録った数（-1 は録っていない）

void echo_capture(const int16_t *mic, const int16_t *ref, const int16_t *out, int gate, int n) {
    int e = s_en;
    if (e < 0) return;
    for (int i = 0; i < n && e < s_elen; i++, e++) {
        int16_t *p = s_em + 4 * e;
        p[0] = mic[i], p[1] = ref[i], p[2] = out[i], p[3] = (int16_t)gate;
    }
    s_en = e;
}

// 声に似た音（基本の高さがゆらぐ 10 倍音までの音を、0.25 秒の音節で区切り、1.5 秒ごとに 0.3 秒休む）を 0.1 秒分作る
static void babble(int16_t *t, int n, uint32_t &tt) {
    static float ph[10], f0 = 140;
    static uint32_t seed = 1;
    for (int i = 0; i < n; i++, tt++) {
        if (tt % 250 == 0) seed = seed * 1664525 + 1013904223, f0 += ((int)(seed >> 24) - 128) / 128.0f * 3, f0 = f0 < 100 ? 100 : f0 > 220 ? 220 : f0;
        float v = 0, w = sinf(3.1415927f * (tt % 6250) / 6250.0f);
        for (int k = 0; k < 10; k++) {
            ph[k] += 6.2831853f * f0 * (k + 1) / 25000;
            if (ph[k] > 6.2831853f) ph[k] -= 6.2831853f;
            v += sinf(ph[k]) / (k + 1);
        }
        t[i] = (int16_t)(tt % 37500 < 30000 ? 2000 * w * w * v : 0);   // 山は 4000 ほど（返事を半分で鳴らす大きさ）
    }
}

// rec は会話（Realtime）をしたまま 13 秒録るだけ（マイクと AEC は会話のもの。鳴らさない）
static void echo_task(void *arg) {
    int mode = (int)(intptr_t)arg;   // 0 掃引、1 喋りながら、2 会話を録る
    bool talk = mode == 1, rec = mode == 2;
    s_elen = 16000 * (mode ? 13 : 5);
    s_em = (int16_t *)heap_caps_malloc(s_elen * 8, MALLOC_CAP_SPIRAM);
    int16_t *voice = talk ? (int16_t *)heap_caps_malloc(8 * 25000 * 2, MALLOC_CAP_SPIRAM) : nullptr;   // 声に似た音 8 秒。
    uint32_t tt = 0;                                // 鳴らしながら作ると間に合わず、マイクの読みも押しのけたので、先に作る
    if (voice) babble(voice, 8 * 25000, tt);
    EXT_RAM_BSS_ATTR static int16_t tone[2500];   // 25 kHz で 0.1 秒
    if (rec && s_em) {
        printf("echo: rec %lld\n", esp_timer_get_time() / 1000);   // ログの時刻（ms）とそろえる
        s_en = 0;
        for (int i = 0; i < 200 && s_en < s_elen; i++) vTaskDelay(pdMS_TO_TICKS(100));   // 聞いていなければ 20 秒であきらめる
    }
    if (!rec) devices_aec(true);
    if (s_em && (voice || !talk) && (rec || devices_mic(true))) {
        if (!rec) {
            vTaskDelay(pdMS_TO_TICKS(400));
            s_en = 0;
        }
        if (talk) {   // 1 静か 1 秒 → 2 声だけ 3 秒 → 3 スピーカーだけ 3 秒 → 4 両方 5 秒。PC が区切りを見て、話す・黙るを出す
            const int secs[4] = {1, 3, 3, 5};
            const int16_t *v = voice;
            for (int k = 0; k < 4; k++) {
                printf("echo: phase %d\n", k + 1);
                for (int j = 0; j < secs[k] * 10; j++) {
                    if (k < 2) memset(tone, 0, sizeof tone);
                    else memcpy(tone, v, sizeof tone), v += 2500;
                    devices_play(25000, tone, 2500);
                }
            }
        } else if (!rec) {
            const float amp[3] = {1000, 4000, 12000};
            float ph = 0;   // S3 の double はソフトで遅く、音が途切れたので float で
            for (int k = 0; k < 3; k++) {
                memset(tone, 0, sizeof tone);
                for (int j = 0; j < 3; j++) devices_play(25000, tone, 2500);   // 0.3 秒の無音
                for (int j = 0; j < 10; j++) {   // 1 秒で 200 Hz → 7 kHz（対数）
                    for (int i = 0; i < 2500; i++) {
                        float f = 200 * expf(3.5553f * (j * 2500 + i) / 25000.0f);   // 3.5553 = ln 35
                        ph += 6.2831853f * f / 25000; if (ph > 6.2831853f) ph -= 6.2831853f;
                        tone[i] = (int16_t)(amp[k] * sinf(ph));
                    }
                    devices_play(25000, tone, 2500);
                }
            }
        }
        memset(tone, 0, sizeof tone);
        while (!rec && s_en < s_elen) devices_play(25000, tone, 2500);
        if (!rec) devices_mic(false);
        s_elen = s_en > 0 ? s_en : 0;   // rec で途中までしか録れなかったとき
        printf("echo: begin %d clip 0\n", s_elen);   // 割れ・あふれ・AEC の時間は mic: のログに出る
        EXT_RAM_BSS_ATTR static char line[2100];
        for (int i = 0; i < s_elen; i += 192) {
            size_t o = 0;
            mbedtls_base64_encode((unsigned char *)line, sizeof line, &o, (const unsigned char *)(s_em + 4 * i), 192 * 8);
            line[o] = 0;
            printf("echo: %d %s\n", i, line);   // USB のシリアルは詰まると字を落とすので、番号をつけて 1 行ずつ待つ
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        printf("echo: end\n");
    } else ESP_LOGE(TAG, "echo: 始められない");
    s_en = -1;
    heap_caps_free(s_em), s_em = nullptr;
    heap_caps_free(voice);
    if (!rec) devices_aec(false);
    vTaskDeleteWithCaps(nullptr);
}

void devices_echo_probe(int mode) { xTaskCreatePinnedToCoreWithCaps(echo_task, "echo", 4096, (void *)(intptr_t)mode, 8, nullptr, 1, MALLOC_CAP_SPIRAM); }   // マイクのタスク（7）より上。下だと AEC に押されて音が途切れた
