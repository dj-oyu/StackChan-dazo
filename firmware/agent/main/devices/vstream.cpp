// カメラの映像を H.264 にして、隣の画面へ流す（docs/video-stream.md）。ESP-Mosaico だけ。
// 設定画面の「カメラ」で始めて止める（仕様の stream）。USB の口に 0x43 のパケットで出し、PC（svg_bridge.py）が Guition へ中継する。
// エンコーダーは esp_h264 のソフトのもの（S31 に H.264 の回路はない）。カメラの絵は devices_camera_yuyv が渡す。
// カメラが使えなければ、動く試験の絵を流す
#include "devices/vstream.h"
#include <atomic>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "draw.h"
#include "esp_attr.h"
#include "esp_h264_enc_single.h"
#include "esp_h264_enc_single_sw.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "vstream";
static constexpr int kW = 240, kH = 240, kFps = 12, kGop = 2 * kFps;   // キーフレームは 2 秒ごと（S31 のソフトのエンコーダーは求めに応じて IDR を入れられない）
static constexpr uint32_t kBitrate = 250 * 1000;   // PC から Guition は約 40 KB/s（2026-12-19 の測り）
static constexpr size_t kPart = 1024, kAuMax = 64 * 1024;
static constexpr uint8_t kPktStream = 0x43;

static std::atomic<bool> s_on;
static TaskHandle_t s_task;

static void pattern(uint8_t *yuyv, int n) {   // 色の帯が横に流れ、真ん中の四角が 1 秒ごとに明るさを変える（Y0 U Y1 V）
    static const uint8_t Y[] = {235, 210, 170, 145, 106, 81, 41, 16}, U[] = {128, 16, 166, 54, 202, 90, 240, 128}, V[] = {128, 146, 16, 34, 222, 240, 110, 128};
    for (int y = 0; y < kH; y++)
        for (int x = 0; x < kW; x += 2, yuyv += 4) {
            const int bar = (x + n * 4) / (kW / 8) % 8;
            const bool box = abs(x - kW / 2) < 30 && abs(y - kH / 2) < 30;
            yuyv[0] = yuyv[2] = box ? (n / kFps % 2 ? 235 : 16) : Y[bar];
            yuyv[1] = box ? 128 : U[bar], yuyv[3] = box ? 128 : V[bar];
        }
}

static void put(const uint8_t *data, size_t n, uint8_t type) {   // パケットを 1 つ、USB の口へ（1 回の fwrite で、ログと混ざらない）
    static EXT_RAM_BSS_ATTR uint8_t frame[kPart + 64];
    size_t len = draw_frame(type, data, n, frame, sizeof frame - 1);
    if (!len) return;
    frame[len++] = '\n';   // 口は \n が来るまで溜める（draw.cpp の say と同じ）
    fwrite(frame, 1, len, stdout), fflush(stdout);
}

static void run(void *) {
    uint8_t *yuv = (uint8_t *)heap_caps_aligned_calloc(64, 1, kW * kH * 2, MALLOC_CAP_SPIRAM);
    uint8_t *au = (uint8_t *)heap_caps_aligned_calloc(64, 1, kAuMax, MALLOC_CAP_SPIRAM);
    static EXT_RAM_BSS_ATTR uint8_t part[8 + kPart];
    esp_h264_enc_cfg_sw_t cfg = {};
    cfg.pic_type = ESP_H264_RAW_FMT_YUYV, cfg.gop = kGop, cfg.fps = kFps, cfg.res = {kW, kH}, cfg.rc = {kBitrate, 20, 40};
    esp_h264_enc_handle_t enc = nullptr;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (!s_on) continue;
        if (!yuv || !au || esp_h264_enc_sw_new(&cfg, &enc) != ESP_H264_ERR_OK || esp_h264_enc_open(enc) != ESP_H264_ERR_OK) {
            ESP_LOGE(TAG, "エンコーダーを始められない");
            if (enc) esp_h264_enc_del(enc), enc = nullptr;
            s_on = false;
            continue;
        }
        const uint32_t id = esp_random() % 0xFFFFFFFEu + 1;
        uint32_t at = 0, sent = 0, fails = 0;
        int64_t next = esp_timer_get_time(), took = 0, grab = 0;
        bool camera = false;
        ESP_LOGI(TAG, "流し始めた（%d×%d、%d fps、番号 %08lx）", kW, kH, kFps, (unsigned long)id);
        for (uint16_t n = 0; s_on; n++) {
            const int64_t now = esp_timer_get_time();   // 遅れても取り戻そうとせず、少なくとも 1 tick は譲る（コア 0 の main のループが止まらないように）
            vTaskDelay(next > now ? pdMS_TO_TICKS((next - now) / 1000) + 1 : 1);
            next = (next > now ? next : now) + 1000000 / kFps;
            const int64_t t0 = esp_timer_get_time();
            if (!(camera = devices_camera_yuyv(yuv, kW, kH))) pattern(yuv, n);
            grab += esp_timer_get_time() - t0;
            esp_h264_enc_in_frame_t in = {};
            in.raw_data = {yuv, (uint32_t)(kW * kH * 2)}, in.pts = n * 90000u / kFps;
            esp_h264_enc_out_frame_t out = {};
            out.raw_data = {au + 8, (uint32_t)(kAuMax - 8)};
            if (esp_h264_enc_process(enc, &in, &out) != ESP_H264_ERR_OK || !out.length) { fails++; continue; }
            took += esp_timer_get_time() - t0;
            const bool key = out.frame_type == ESP_H264_FRAME_TYPE_IDR || out.frame_type == ESP_H264_FRAME_TYPE_I;
            const uint32_t len = out.length;   // VIDEO.md の頭: 'V'、キーか、番号、長さ
            au[0] = 0x56, au[1] = key, au[2] = n & 0xff, au[3] = n >> 8;
            memcpy(au + 4, &len, 4);
            for (uint32_t done = 0; done < len + 8;) {
                const uint32_t k = len + 8 - done < kPart ? len + 8 - done : kPart;
                memcpy(part, &id, 4), memcpy(part + 4, &at, 4), memcpy(part + 8, au + done, k);
                put(part, 8 + k, kPktStream);
                done += k, at += k;
            }
            if (++sent % (5 * kFps) == 0) {
                ESP_LOGI(TAG, "%lu 枚（%s）、1 枚 %lu ms（うち取り込み %lu ms）、%lu KB、失敗 %lu", (unsigned long)sent, camera ? "カメラ" : "試験の絵",
                         (unsigned long)(took / 1000 / (5 * kFps)), (unsigned long)(grab / 1000 / (5 * kFps)), (unsigned long)(at >> 10), (unsigned long)fails);
                took = grab = 0;
            }
        }
        devices_camera_yuyv(nullptr, 0, 0);
        put((const uint8_t *)"{\"stream\":0}", 12, 0x40);   // 終わり。PC が Guition へ伝えて、デモに戻す
        esp_h264_enc_close(enc), esp_h264_enc_del(enc), enc = nullptr;
        ESP_LOGI(TAG, "止めた（%lu 枚）", (unsigned long)sent);
    }
}

void vstream_set(bool on) {
    if (on == s_on) return;
    s_on = on;
    if (!s_task)   // 符号化は重いので、文字起こし（コア 1）と分けてコア 0 で。main のループ（1）と同じ優先度で時間を分け合う（上にすると、触っても止められない）
        xTaskCreatePinnedToCoreWithCaps(run, "vstream", 32 * 1024, nullptr, 1, &s_task, 0, MALLOC_CAP_SPIRAM);
    if (s_task) xTaskNotifyGive(s_task);
}
