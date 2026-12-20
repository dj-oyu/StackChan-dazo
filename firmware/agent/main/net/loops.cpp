#include "net/loops.h"
#include <atomic>
#include <stdio.h>
#include <string.h>
#include "draw.h"
#include "groove.h"
#include "net/music.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_opus_dec.h"
#include "esp_opus_enc.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "loops";
static constexpr uint8_t kSubtype = 0x47;                 // partitions.csv の loops
static constexpr int kAhead = 26, kFirst = 72;             // 鳴っている所より 0.52 秒先まで作る / 鳴り始める前に渡す数（bridge.py と同じ）
static constexpr size_t kSceneMax = 6 * 1024, kOpusMax = 1275;

struct Cue { int mood, energy; char title[49]; };
static const uint8_t *s_pkt[kLoops][kLoopFrames];        // ループ k の i 番目の Opus（区画を PSRAM に写したもの）
static uint16_t s_len[kLoops][kLoopFrames];
static std::atomic<bool> s_loaded, s_fresh;              // ループを読めた / 主のタスクから新しい頼みがある
static SemaphoreHandle_t s_lock;                          // s_want と s_scene を守る
static Cue s_want, s_now;                                 // 頼まれたもの（主のタスク）/ 鳴らしているもの（このタスク）
static char s_scene[kSceneMax];
static bool s_scene_new;
static std::atomic<int64_t> s_origin;
static TaskHandle_t s_task;

static bool load() {   // 形: "GRV1"、ループ 6 本 × 400 フレームの（長さ u16 LE ＋ Opus）
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)kSubtype, "loops");
    uint8_t *b = p ? (uint8_t *)heap_caps_malloc(p->size, MALLOC_CAP_SPIRAM) : nullptr;   // flash を直に読むと遅い（voice/tts.cpp）
    if (!b || esp_partition_read(p, 0, b, p->size) != ESP_OK || memcmp(b, "GRV1", 4)) return heap_caps_free(b), false;
    size_t at = 4;
    for (int k = 0; k < kLoops; k++)
        for (int i = 0; i < kLoopFrames; i++) {
            if (at + 2 > p->size) return heap_caps_free(b), false;
            s_len[k][i] = (uint16_t)(b[at] | b[at + 1] << 8), s_pkt[k][i] = b + at + 2;
            at += 2 + s_len[k][i];
            if (!s_len[k][i] || s_len[k][i] > kOpusMax || at > p->size) return heap_caps_free(b), false;
        }
    ESP_LOGI(TAG, "ループを読んだ（%u KB）", (unsigned)(at / 1024));
    return true;
}

static void scene(const Cue &c) {   // 次に出す画面を置く。出すのは主のタスク
    static char svg[kSceneMax];
    if (!groove_svg(c.mood, c.energy, c.title, svg, sizeof svg)) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_scene, svg, sizeof svg), s_scene_new = true;
    xSemaphoreGive(s_lock);
}

static void task(void *) {
    if (!load()) {
        ESP_LOGW(TAG, "区画 loops にループがないので、produce は使わない");
        vTaskDelete(nullptr);
    }
    void *dec[kLoops] = {}, *enc = nullptr;
    esp_opus_dec_cfg_t dc = ESP_OPUS_DEC_CONFIG_DEFAULT();
    dc.sample_rate = 48000, dc.channel = ESP_AUDIO_MONO, dc.frame_duration = ESP_OPUS_DEC_FRAME_DURATION_20_MS;
    esp_opus_enc_config_t ec = ESP_OPUS_ENC_CONFIG_DEFAULT();
    ec.sample_rate = 48000, ec.channel = ESP_AUDIO_MONO, ec.bitrate = 96000, ec.frame_duration = ESP_OPUS_ENC_FRAME_DURATION_20_MS;
    ec.application_mode = ESP_OPUS_ENC_APPLICATION_AUDIO, ec.enable_vbr = false;   // bridge.py と同じ 96 kbps、固定
    int16_t *pcm = (int16_t *)heap_caps_malloc((kLoops + 1) * kLoopFrame * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    uint8_t *out = (uint8_t *)heap_caps_malloc(2 + kOpusMax, MALLOC_CAP_SPIRAM);
    bool ok = pcm && out && esp_opus_enc_open(&ec, sizeof ec, &enc) == ESP_AUDIO_ERR_OK;
    for (int k = 0; ok && k < kLoops; k++) ok = esp_opus_dec_open(&dc, sizeof dc, &dec[k]) == ESP_AUDIO_ERR_OK;
    if (!ok) {
        ESP_LOGE(TAG, "Opus を開けない");
        vTaskDelete(nullptr);
    }
    s_loaded = true;
    const int16_t *loop[kLoops];
    for (int k = 0; k < kLoops; k++) loop[k] = pcm + (k + 1) * kLoopFrame;
    Groove g = {};
    uint32_t id = 0;
    bool on = false;      // 鳴らしている（id が 0 なら、次の周で曲を始める）
    int at = -1;          // 画面を替えるフレーム（なければ -1）
    bool ended = false;   // 曲の終わりを渡した
    int64_t spent = 0, since = esp_timer_get_time();
    int made = 0;
    for (;;) {
        if (!on && !s_fresh) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (s_fresh.exchange(false)) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            const Cue c = s_want;
            xSemaphoreGive(s_lock);
            if (c.mood == kGrooveStop) {
                if (on) draw_song_stop();
                on = false, id = 0, at = -1, s_origin = 0, s_now = c;
                scene(c);
                continue;
            }
            s_now = c;
            if (on) at = groove_cue(g, c.mood, c.energy);
            else on = true, id = 0;   // 下で曲を始める
        }
        if (!on) continue;
        int64_t origin = 0;
        const int state = id ? draw_song_where(id, &origin) : DRAW_SONG_OVER;
        if (state == DRAW_SONG_NONE) {   // 止められたか、別の曲（robot_music）に替わった
            ESP_LOGI(TAG, "ループを止めた（ほかの曲か、止める頼み）");
            on = false, id = 0, s_origin = 0;
            continue;
        }
        if (state != DRAW_SONG_FLOWING) {   // 初め、曲の終わりまで鳴った、相手が答えない: 頭から次の曲
            if (id && state == DRAW_SONG_LOST) ESP_LOGW(TAG, "画面が曲を受け取らないので、頭からやり直す");
            music_quiet();
            if (!(id = draw_song_start())) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
            const Cue c = s_now;
            groove_start(g, c.mood, c.energy), at = 0, ended = false, origin = 0;
        }
        s_origin = origin;
        const int64_t now = esp_timer_get_time();
        const int clock = origin ? (int)((now - origin) / 20000) : 0;   // 鳴っているフレーム
        int until = origin ? clock + kAhead : kFirst;
        if (until > kGrooveSongFrames) until = kGrooveSongFrames;
        while (g.idx < until) {
            const int64_t t0 = esp_timer_get_time();
            const int i = g.idx % kLoopFrames;
            for (int k = 0; k < kLoops; k++) {   // 重みが 0 のループも解く（Opus の前のフレームの続きを保つ）
                esp_audio_dec_in_raw_t in = {};
                in.buffer = (uint8_t *)s_pkt[k][i], in.len = s_len[k][i];
                esp_audio_dec_out_frame_t o = {};
                o.buffer = (uint8_t *)(pcm + (k + 1) * kLoopFrame), o.len = kLoopFrame * sizeof(int16_t);
                esp_audio_dec_info_t info;
                if (esp_opus_dec_decode(dec[k], &in, &o, &info) != ESP_AUDIO_ERR_OK || o.decoded_size != kLoopFrame * sizeof(int16_t))
                    memset(pcm + (k + 1) * kLoopFrame, 0, kLoopFrame * sizeof(int16_t));
            }
            groove_frame(g, loop, pcm);
            esp_audio_enc_in_frame_t fi = {};
            fi.buffer = (uint8_t *)pcm, fi.len = kLoopFrame * sizeof(int16_t);
            esp_audio_enc_out_frame_t fo = {};
            fo.buffer = out + 2, fo.len = kOpusMax;
            const bool coded = esp_opus_enc_process(enc, &fi, &fo) == ESP_AUDIO_ERR_OK && fo.encoded_bytes;
            spent += esp_timer_get_time() - t0, made++;
            if (!coded) continue;
            out[0] = (uint8_t)fo.encoded_bytes, out[1] = (uint8_t)(fo.encoded_bytes >> 8);
            if (!draw_song_put(id, out, 2 + fo.encoded_bytes)) break;   // 次の周で、止められたか替わったかを見る
        }
        if (g.idx == kGrooveSongFrames && !ended) draw_song_end(id), ended = true;
        if (at >= 0 && (at == 0 || clock + 2 >= at)) scene(s_now), at = -1;   // 小節の頭の 40 ms 前に替える（絵を作る時間）
        if (now - since > 10 * 1000000) {   // 測った重さ（20 ms の音 1 つに、解く 6 本と混ぜると符号にするので何 ms か）
            if (made) ESP_LOGI(TAG, "1 フレームに %.2f ms（%d フレーム）", spent / 1000.0 / made, made);
            spent = 0, made = 0, since = now;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void loops_init() {
    s_lock = xSemaphoreCreateMutex();
    // Opus の符号化は 24 KB 近くスタックを使う（voice/stt.cpp）。flash に書かないので PSRAM に。声（コア 1 の 7〜8）より低く、絵（コア 0）とは別のコアで
    if (!s_lock || xTaskCreatePinnedToCoreWithCaps(task, "loops", 40960, nullptr, 4, &s_task, 1, MALLOC_CAP_SPIRAM) != pdPASS) ESP_LOGE(TAG, "ループのタスクを始められない");
}

bool loops_ready() { return s_loaded && draw_song_ready(); }

void loops_cue(int mood, int energy, const char *title) {
    if (!s_task) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_want.mood = mood, s_want.energy = energy;
    snprintf(s_want.title, sizeof s_want.title, "%s", title);
    xSemaphoreGive(s_lock);
    s_fresh = true;
    xTaskNotifyGive(s_task);
}

const char *loops_scene(int64_t *origin) {
    static char svg[kSceneMax];
    *origin = s_origin;
    if (!s_lock) return nullptr;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool fresh = s_scene_new;
    if (fresh) memcpy(svg, s_scene, sizeof svg), s_scene_new = false;
    xSemaphoreGive(s_lock);
    return fresh ? svg : nullptr;
}
