// 文字起こし（Ralomi 990k。実機だけ）。マイク → log-Mel（voice/listen.cpp）→ 1 秒（100 フレーム）ずつモデル（esp-dl）→ かな。
// モデルは区画 stt の .espdl（ralomi_w16a16_stream100。next/voice_data.ps1 で書く）を mmap したまま読む（param_copy=false）。
// 作業のテンソルは PSRAM に置く（max_internal_size=0）。1 秒ごとに、各ブロックの直前 8 ステップ（state_0〜）を次の 1 秒に渡す。
// 使い方は配布元のファーム（ayousanz/ralomi の esp32s3/firmware/main/main.cpp、Apache-2.0）と同じ
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "devices/devices.h"
#include "dl_model_base.hpp"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "voice/listen.h"
#include "voice/voice.h"

using namespace listen;

static const char *TAG = "stt";
static constexpr int kSubsampling = 4, kMaxStates = 8, kRead = 320;
static dl::Model *s_model;
static dl::TensorBase *s_in, *s_out;
static struct { dl::TensorBase *in, *out; uint8_t *saved; } s_state[kMaxStates];
static int s_states, s_chunk;   // 状態の数、1 回に渡すフレームの数
static float *s_feat;           // 1 回分の log-Mel（PSRAM）
EXT_RAM_BSS_ATTR static Mel s_mel;
EXT_RAM_BSS_ATTR static int16_t s_pcm[kRead];
EXT_RAM_BSS_ATTR static char s_text[512];
EXT_RAM_BSS_ATTR static Beam s_beam;   // CTC の読み出し（ビーム探索、voice/listen.h）
static int64_t s_run_us;
static volatile bool s_on, s_busy;
static volatile int s_result = -1;   // 1: 聞き取った、0: 何も聞き取れなかった、-1: まだ
static volatile int s_stage;         // voice_listen_stage の値
static TaskHandle_t s_task;
static const int16_t *s_src;   // 試しの音（voice_stt_test の pcm）。あればマイクの代わりに読む
static bool s_test;            // 試し（voice_stt_test）。段と結果を「stt: 」の行で出す
static int s_src_n;

// 試しの音から kRead サンプルを読む。読み終わったら無音を返し、話し終わりを決めさせる
static int src_read(int16_t *pcm) {
    int k = s_src_n < kRead ? s_src_n : kRead;
    memcpy(pcm, s_src, k * sizeof *pcm);
    memset(pcm + k, 0, (kRead - k) * sizeof *pcm);
    s_src += k, s_src_n -= k;
    return kRead;
}

static void mem(const char *at) {
    ESP_LOGI(TAG, "%s: 内蔵 %u（最大の塊 %u、最小 %u）PSRAM %u（最大の塊 %u）", at, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

// frames 個（s_chunk まで。足りない分は 0）を渡して 1 回動かし、frames / 4 ステップを読み出す。
// log-Mel に gain（音量合わせ。listen.h の ep_offset）を足す
static void feed(int frames, float gain) {
    int16_t *x = s_in->get_element_ptr<int16_t>();
    const float inv = ldexpf(1.0f, -s_in->get_exponent());
    memset(x, 0, s_in->get_bytes());
    for (int i = 0; i < frames * kMel; i++) x[i] = dl::quantize<int16_t>(s_feat[i] + gain, inv);
    for (int i = 0; i < s_states; i++) memcpy(s_state[i].in->get_element_ptr(), s_state[i].saved, s_state[i].in->get_bytes());
    int64_t t0 = esp_timer_get_time();
    s_model->run();
    s_run_us += esp_timer_get_time() - t0;
    const int16_t *y = s_out->get_element_ptr<int16_t>();
    const float scale = ldexpf(1.0f, s_out->get_exponent());
    float logit[kTokens];
    for (int t = 0; t < frames / kSubsampling; t++) {
        for (int k = 0; k < kTokens; k++) logit[k] = y[t * kTokens + k] * scale;
        beam_step(s_beam, logit);
    }
    for (int i = 0; i < s_states; i++) memcpy(s_state[i].saved, s_state[i].out->get_element_ptr(), s_state[i].in->get_bytes());
}

// 話し終わるか、止められるまで聞く
static void listen_once() {
    mem("聞く前");
    if (!s_src && !devices_mic(true)) {
        ESP_LOGE(TAG, "マイクを始められなかった");
        s_result = 0;
        return;
    }
    mel_reset(s_mel);
    Endpoint ep;
    ep_reset(ep);
    for (int i = 0; i < s_states; i++) memset(s_state[i].saved, 0, s_state[i].in->get_bytes());
    beam_reset(s_beam);
    s_run_us = 0;
    int have = 0, frames = 0;
    int64_t start = esp_timer_get_time();
    Ep r = EP_MORE;
    float out[4 * kMel], db[4];   // 20 ms の音から出るのは 2 フレームまで
    while (s_on && r == EP_MORE) {
        int n = s_src ? src_read(s_pcm) : devices_mic_read(s_pcm, kRead);
        int got = mel_push(s_mel, s_pcm, n, out, db, 4);
        for (int f = 0; f < got && r == EP_MORE; f++) {
            memcpy(s_feat + have * kMel, out + f * kMel, sizeof(float) * kMel);
            frames++;
            bool spoke = ep.spoke;
            r = ep_step(ep, db[f]);
            s_stage = !ep.spoke ? 0 : r == EP_END || ep.quiet >= kEndFrames * 3 / 4 ? 2 : 1;   // 黙り始めたら、文字にしていると見せる
            if (ep.spoke && !spoke && s_test) printf("stt: voice started\n"), fflush(stdout);
            if (ep.spoke && !spoke) ESP_LOGI(TAG, "話し始めた: %d フレーム目（%.0f dBFS、周り %.0f dBFS）", frames, db[f], ep.floor);
            if (++have == s_chunk) feed(have, ep_offset(ep)), have = 0;
        }
    }
    int64_t end = esp_timer_get_time();
    int lag = (int)((end - start) / 1000) - frames * 10;   // 話し終わりを決めたフレームが録れてから、何 ms 遅れて読んだか
    if (r == EP_END && have > 0) feed(have, ep_offset(ep));
    beam_text(s_beam, s_text, sizeof s_text);
    int tail = (int)((esp_timer_get_time() - end) / 1000);
    mem("聞いている間");
    if (!s_src && !devices_mic(false)) ESP_LOGE(TAG, "マイクの DMA が作業領域に返っていない");
    if (!s_on) return;
    // 話し終わってから結果までは、静かな 0.8 秒（kEndFrames）＋ 読む遅れ（lag）＋ 残りの推論（tail）
    ESP_LOGI(TAG, "%s: %d フレーム、推論 %d ms（RTF %.2f）、lag %d ms、tail %d ms、音量 %+.0f dB、%u バイト", r == EP_END ? "話し終わった" : "何も言わなかった",
             frames, (int)(s_run_us / 1000), s_run_us / (frames * 10000.0), lag, tail, ep_offset(ep) * 10 / logf(10.0f), (unsigned)strlen(s_text));
    ESP_LOGI(TAG, "かな: %s", s_text);
    if (s_test) printf("stt: %s | %d frames, infer %d ms, gain %+.0f dB\n", s_text, frames, (int)(s_run_us / 1000), ep_offset(ep) * 10 / logf(10.0f)), fflush(stdout);
    s_result = r == EP_END && s_text[0] ? 1 : 0;
}

static void task(void *) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (s_on) listen_once();
        s_busy = false;
    }
}

// 区画の mmap はキャッシュを止めるので、スタックが内蔵にある起動のタスクで開く。モデルの中の小さな確保も PSRAM に置く
void voice_listen_init() {
    mel_init();
    beam_hotword(s_beam, "すたっくちゃん");   // 自分の名前（貪欲法では「つたくちゃ」などになった）
    int64_t t0 = esp_timer_get_time();
    heap_caps_malloc_extmem_enable(0);
#if CONFIG_SC_BOARD_MOSAICO   // ESP-Mosaico は flash を mmap で読むと極端に遅い（voice/tts.cpp と同じ）。PSRAM（32 MB）に写して読む
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "stt");
    void *copy = p ? heap_caps_aligned_alloc(64, p->size, MALLOC_CAP_SPIRAM) : nullptr;
    if (!copy || esp_partition_read(p, 0, copy, p->size) != ESP_OK) {
        heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);
        ESP_LOGE(TAG, "区画 stt を PSRAM に写せない");
        return free(copy);
    }
    s_model = new dl::Model((const char *)copy, fbs::MODEL_LOCATION_IN_FLASH_RODATA, 0, dl::MEMORY_MANAGER_GREEDY, nullptr, false);
#else
    s_model = new dl::Model("stt", fbs::MODEL_LOCATION_IN_FLASH_PARTITION, 0, dl::MEMORY_MANAGER_GREEDY, nullptr, false);
#endif
    heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);
    auto &in = s_model->get_inputs();
    auto &out = s_model->get_outputs();
    s_in = in.count("log_mel_features") ? in.at("log_mel_features") : nullptr;
    s_out = out.count("logits") ? out.at("logits") : nullptr;
    if (!s_in || !s_out || s_in->get_dtype() != dl::DATA_TYPE_INT16 || s_out->get_dtype() != dl::DATA_TYPE_INT16 ||
        s_out->shape.back() != kTokens) {
        ESP_LOGE(TAG, "モデルの入出力が想定と違う（区画 stt に ralomi_w16a16_stream100 を書く）");
        return;
    }
    for (auto &[name, t] : in) {
        if (name.rfind("state_", 0) != 0 || s_states == kMaxStates || !out.count("next_" + name)) continue;
        dl::TensorBase *next = out.at("next_" + name);
        if (next->get_exponent() != t->get_exponent() || next->get_bytes() != t->get_bytes()) continue;   // そのまま写せるものだけ
        s_state[s_states++] = {t, next, (uint8_t *)heap_caps_malloc(t->get_bytes(), MALLOC_CAP_SPIRAM)};
    }
    s_chunk = s_in->shape[1];
    s_feat = (float *)heap_caps_malloc(sizeof(float) * kMel * s_chunk, MALLOC_CAP_SPIRAM);
    ESP_LOGI(TAG, "モデルを開いた（%d ms）: %d フレームずつ、状態 %d 個、読み %d 個", (int)((esp_timer_get_time() - t0) / 1000), s_chunk, s_states,
             s_out->shape.back());
    mem("モデルを開いたあと");
#if CONFIG_SC_BOARD_MOSAICO   // 読み上げと同じく、core 1 の Tailscale のタスク（5・7）より上にする（voice/tts.cpp）。マイクを待つ間は休む
    constexpr UBaseType_t kPrio = 8;
#else
    constexpr UBaseType_t kPrio = 5;
#endif
    xTaskCreatePinnedToCoreWithCaps(task, "stt", 24576, nullptr, kPrio, &s_task, 1, MALLOC_CAP_SPIRAM);
}

void voice_stt(bool on) {
    ESP_LOGI("dev", "stt=%d", on);
    if (on && !s_task) s_result = 0;   // モデルがなければ、何も聞き取れなかったことにする
    if (!s_task || on == s_on) return;
    if (on) {
        s_result = -1;
        s_stage = 0;
        s_busy = true;
        s_on = true;
        xTaskNotifyGive(s_task);
        return;
    }
    s_on = false;
    while (s_busy) vTaskDelay(pdMS_TO_TICKS(10));   // 次の持ち主（読み上げ）より先に、マイクと作業領域を返す
}

int voice_listen_stage() { return s_stage; }

#if CONFIG_SC_BOARD_MOSAICO
// 1 回聞いて結果を出す（pcm があればマイクの代わりに読む）。試しの結果は会話に渡さない
static void test_once(const int16_t *pcm, int n) {
    voice_stt(false);
    s_src = pcm, s_src_n = n, s_test = true;
    voice_stt(true);
    if (!pcm) printf("stt: listening\n"), fflush(stdout);
    while (s_busy) vTaskDelay(pdMS_TO_TICKS(20));
    s_src = nullptr, s_test = false, s_result = -1;
}

void voice_stt_test(const char *arg) {
    if (strcmp(arg, "mic") == 0) return test_once(nullptr, 0);
    int n = strncmp(arg, "pcm ", 4) == 0 ? atoi(arg + 4) : 0;
    int16_t *pcm = n > 0 && n <= 15 * kRate ? (int16_t *)heap_caps_malloc(n * sizeof *pcm, MALLOC_CAP_SPIRAM) : nullptr;
    if (!pcm || !s_task) {
        printf("stt: bad %s\n", arg), fflush(stdout);
        return free(pcm);
    }
    printf("stt: ready\n"), fflush(stdout);
    size_t got = mosaico_usb_recv((uint8_t *)pcm, n * sizeof *pcm, 3000);
    if (got == n * sizeof *pcm) test_once(pcm, n);
    else printf("stt: got %u of %u bytes\n", (unsigned)got, (unsigned)(n * sizeof *pcm)), fflush(stdout);
    free(pcm);
}
#endif

int voice_heard(char *out, size_t cap) {
    int r = s_result;
    if (r < 0 || s_busy) return -1;
    s_result = -1;
    if (r > 0) snprintf(out, cap, "%s", s_text);
    return r;
}
