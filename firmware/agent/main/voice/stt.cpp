// 文字起こし（Ralomi 990k。実機だけ）。マイク → log-Mel（voice/listen.cpp）→ 1 秒（100 フレーム）ずつモデル（esp-dl）→ かな。
// モデルは区画 stt の .espdl（ralomi_w16a16_stream100。agent/voice_data.ps1 で書く）を mmap したまま読む（param_copy=false）。
// 作業のテンソルは PSRAM に置く（max_internal_size=0）。1 秒ごとに、各ブロックの直前 8 ステップ（state_0〜）を次の 1 秒に渡す。
// 使い方は配布元のファーム（ayousanz/ralomi の esp32s3/firmware/main/main.cpp、Apache-2.0）と同じ
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "devices/devices.h"
#include "devices/audio_memory.h"
#include <new>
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
#if CONFIG_SC_BOARD_MOSAICO
#include "esp_opus_enc.h"
#include "voice/cloud_stt.h"
#endif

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
#if CONFIG_SC_BOARD_MOSAICO   // クラウドの文字起こし（voice/cloud_stt.cpp）に送るため、聞いた音をためる（PSRAM、10 秒）
static constexpr int kRecMax = kMaxFrames * kHop + kRead, kPreFrames = 30, kPostFrames = 30;   // 声の前後に 0.3 秒ずつ付けて送る
static int16_t *s_rec;
static int s_rec_n;
EXT_RAM_BSS_ATTR static char s_kana[512];   // 本体（Ralomi）のかな。クラウドの結果と並べてログに出す
// 送る形式（コンソールの sttfmt で変える）。Opus なら聞きながら 20 ms ずつ符号にしてためる（ESP の送信は毎秒 15〜33 KB しか出ず、
// 無圧縮の 110〜150 KB に 4〜7 秒かかった。2026-12-11）。フレーム k は録った音の [k*320, (k+1)*320) サンプル
static constexpr int kOpusFrame = 320, kOpusMax = kRecMax / kOpusFrame + 1, kOpusPool = 64 * 1024;
static int s_opus_kbps = 16, s_opus_cplx = 5;   // 0 kbps なら無圧縮
static void *s_opus;                 // 聞いている間だけ開く
static uint8_t *s_opus_pool, *s_body;   // パケットを続けて置く所 / 送る中身（長さ＋パケット）。PSRAM
static uint32_t *s_opus_off;         // フレーム k のパケットは s_opus_pool[off[k], off[k+1])
static int s_opus_n, s_opus_have, s_opus_out_max;
static int16_t s_opus_in[kOpusFrame];
static int64_t s_opus_us;

void cloud_stt_format(int kbps, int complexity) {
    s_opus_kbps = kbps < 0 ? 0 : kbps > 64 ? 64 : kbps;
    s_opus_cplx = complexity < 0 ? 0 : complexity > 10 ? 10 : complexity;
}

static void opus_begin() {
    s_opus_n = s_opus_have = 0, s_opus_us = 0;
    if (!s_opus_kbps || !s_opus_pool) return;
    esp_opus_enc_config_t cfg = ESP_OPUS_ENC_CONFIG_DEFAULT();
    cfg.sample_rate = kRate, cfg.channel = ESP_AUDIO_MONO, cfg.bitrate = s_opus_kbps * 1000;
    cfg.frame_duration = ESP_OPUS_ENC_FRAME_DURATION_20_MS, cfg.application_mode = ESP_OPUS_ENC_APPLICATION_VOIP;
    cfg.complexity = s_opus_cplx, cfg.enable_vbr = true;
    int in = 0;
    if (esp_opus_enc_open(&cfg, sizeof cfg, &s_opus) != ESP_AUDIO_ERR_OK || !s_opus ||
        esp_opus_enc_get_frame_size(s_opus, &in, &s_opus_out_max) != ESP_AUDIO_ERR_OK || in != kOpusFrame * 2) {
        ESP_LOGE(TAG, "Opus を開けない（in %d）。無圧縮で送る", in);
        if (s_opus) esp_opus_enc_close(s_opus), s_opus = nullptr;
    }
    s_opus_off[0] = 0;
}

// 聞いた音を足し、320 サンプルそろうたびに 1 フレーム符号にする
static void opus_push(const int16_t *pcm, int n) {
    while (s_opus && n > 0) {
        int k = kOpusFrame - s_opus_have < n ? kOpusFrame - s_opus_have : n;
        memcpy(s_opus_in + s_opus_have, pcm, k * sizeof *pcm);
        s_opus_have += k, pcm += k, n -= k;
        if (s_opus_have < kOpusFrame) return;
        s_opus_have = 0;
        uint32_t at = s_opus_off[s_opus_n];
        if (s_opus_n + 1 >= kOpusMax || at + s_opus_out_max > (uint32_t)kOpusPool) return;   // 10 秒を超えた分は送らない
        esp_audio_enc_in_frame_t fi = {};
        fi.buffer = (uint8_t *)s_opus_in, fi.len = kOpusFrame * 2;
        esp_audio_enc_out_frame_t fo = {};
        fo.buffer = s_opus_pool + at, fo.len = (uint32_t)s_opus_out_max;
        int64_t t0 = esp_timer_get_time();
        bool ok = esp_opus_enc_process(s_opus, &fi, &fo) == ESP_AUDIO_ERR_OK;
        s_opus_us += esp_timer_get_time() - t0;
        s_opus_off[s_opus_n + 1] = at + (ok ? fo.encoded_bytes : 0);
        s_opus_n++;
    }
}

// サンプル [from, to) にかかるフレームを、長さ（uint16 LE）＋パケットで s_body に並べる。並べたバイト数を返す（空のパケットは飛ばす）
static int opus_body(int from, int to) {
    int k0 = from / kOpusFrame, k1 = (to + kOpusFrame - 1) / kOpusFrame, o = 0;
    for (int k = k0; k < k1 && k < s_opus_n; k++) {
        uint32_t len = s_opus_off[k + 1] - s_opus_off[k];
        if (!len) continue;
        s_body[o] = (uint8_t)len, s_body[o + 1] = (uint8_t)(len >> 8);
        memcpy(s_body + o + 2, s_opus_pool + s_opus_off[k], len);
        o += 2 + (int)len;
    }
    return o;
}
#endif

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
    [[maybe_unused]] int onset = -1;   // 話し始めたフレーム（クラウドに送る範囲）
#if CONFIG_SC_BOARD_MOSAICO
    s_rec_n = 0;
    opus_begin();
#endif
    int64_t start = esp_timer_get_time();
    Ep r = EP_MORE;
    float out[4 * kMel], db[4];   // 20 ms の音から出るのは 2 フレームまで
    while (s_on && r == EP_MORE) {
        int n = s_src ? src_read(s_pcm) : devices_mic_read(s_pcm, kRead);
        int got = mel_push(s_mel, s_pcm, n, out, db, 4);
#if CONFIG_SC_BOARD_MOSAICO
        if (s_rec && s_rec_n + n <= kRecMax) memcpy(s_rec + s_rec_n, s_pcm, n * sizeof *s_pcm), s_rec_n += n;
        opus_push(s_pcm, n);
#endif
        for (int f = 0; f < got && r == EP_MORE; f++) {
            memcpy(s_feat + have * kMel, out + f * kMel, sizeof(float) * kMel);
            frames++;
            bool spoke = ep.spoke;
            r = ep_step(ep, db[f]);
            s_stage = !ep.spoke ? 0 : r == EP_END || ep.quiet >= kEndFrames * 3 / 4 ? 2 : 1;   // 黙り始めたら、文字にしていると見せる
            if (ep.spoke && !spoke && s_test) printf("stt: voice started\n"), fflush(stdout);
            if (ep.spoke && !spoke) onset = frames - kOnsetFrames;
#if CONFIG_SC_BOARD_MOSAICO
            if (ep.spoke && !spoke) cloud_stt_warm();   // 話している間に Space につないでおく（TLS の握手 1〜2 秒を隠す）
#endif
            if (ep.spoke && !spoke) ESP_LOGI(TAG, "話し始めた: %d フレーム目（%.0f dBFS、周り %.0f dBFS）", frames, db[f], ep.floor);
            if (++have == s_chunk) feed(have, ep_offset(ep)), have = 0;
        }
    }
    int64_t end = esp_timer_get_time();
#if CONFIG_SC_BOARD_MOSAICO
    const bool opus = s_opus != nullptr;   // 符号にしたパケットは s_opus_pool に残る
    if (s_opus) esp_opus_enc_close(s_opus), s_opus = nullptr;
#endif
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
    const float gain_db = ep_offset(ep) * 10 / logf(10.0f);
#if CONFIG_SC_BOARD_MOSAICO
    // 話し終わったら、声の 0.3 秒前から最後の声の 0.3 秒あとまでをクラウドに送る。届けばその読み（漢字かな交じり）を使う
    const bool cloud = r == EP_END && onset >= 0 && cloud_stt_ready();
    if (cloud) {
        int from = (onset - kPreFrames) * kHop, to = (frames - ep.quiet + kPostFrames) * kHop;
        from = from < 0 ? 0 : from, to = to > s_rec_n ? s_rec_n : to;
        snprintf(s_kana, sizeof s_kana, "%s", s_text);
        CloudSttStats st;
        int bytes = opus ? opus_body(from, to) : (to - from) * (int)sizeof *s_rec;
        const void *body = opus ? (const void *)s_body : (const void *)(s_rec + from);
        bool ok = to > from && bytes > 0 &&
                  cloud_stt(body, bytes, opus ? "application/x-opus-frames" : "application/octet-stream", gain_db, s_text, sizeof s_text, &st);
        if (!ok) snprintf(s_text, sizeof s_text, "%s", s_kana);   // 届かなければ本体のかなのまま
        char fmt[48];
        if (opus) snprintf(fmt, sizeof fmt, "opus %d kbps c%d, enc %d ms", s_opus_kbps, s_opus_cplx, (int)(s_opus_us / 1000));
        else snprintf(fmt, sizeof fmt, "pcm");
        ESP_LOGI(TAG, "クラウド%s: %s（%s、%.2f 秒 %d バイト、接続 %d ms（%s）、送信 %d ms、Space %d ms、全部 %d ms、HTTP %d）", ok ? "" : "に届かない", ok ? s_text : "-", fmt,
                 (to - from) / (float)kRate, st.bytes, st.connect_ms, st.retried ? "つなぎ直した" : st.reused ? "前の接続" : "新しく", st.upload_ms, st.server_ms, st.total_ms, st.status);
        if (s_test)
            printf("stt: %s | kana %s | cloud %s (%s): %.2f s %d B, connect %d ms (%s), upload %d ms, server %d ms, total %d ms, gain %+.0f dB\n", s_text, s_kana,
                   ok ? "ok" : "failed", fmt, (to - from) / (float)kRate, st.bytes, st.connect_ms,
                   st.retried ? "reconnected" : st.reused ? "reused" : "new", st.upload_ms, st.server_ms, st.total_ms, gain_db),
                fflush(stdout);
    }
    if (!cloud)
#endif
    if (s_test) printf("stt: %s | %d frames, infer %d ms, gain %+.0f dB\n", s_text, frames, (int)(s_run_us / 1000), gain_db), fflush(stdout);
    s_result = r == EP_END && s_text[0] ? 1 : 0;
}

static void task(void *) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (s_on && audio_gate.take()) {
            [[maybe_unused]] auto *in = new (&audio_memory.input) AudioMemory::Input;
#if CONFIG_SC_BOARD_MOSAICO
            s_rec = in->record, s_opus_pool = in->opus, s_body = in->body, s_opus_off = in->offsets;
#endif
            listen_once();
            audio_gate.release();
        } else s_result = 0;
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
#if CONFIG_SC_BOARD_MOSAICO
    auto &mic = audio_memory.input;
    static_assert(sizeof mic.record == kRecMax * sizeof *s_rec && sizeof mic.opus == kOpusPool);
    static_assert(sizeof mic.body == kOpusPool + 2 * kOpusMax && sizeof mic.offsets == (kOpusMax + 1) * sizeof *s_opus_off);
#endif
    s_feat = (float *)heap_caps_malloc(sizeof(float) * kMel * s_chunk, MALLOC_CAP_SPIRAM);
    ESP_LOGI(TAG, "モデルを開いた（%d ms）: %d フレームずつ、状態 %d 個、読み %d 個", (int)((esp_timer_get_time() - t0) / 1000), s_chunk, s_states,
             s_out->shape.back());
    mem("モデルを開いたあと");
#if CONFIG_SC_BOARD_MOSAICO   // 読み上げと同じく、core 1 の Tailscale のタスク（5・7）より上にする（voice/tts.cpp）。マイクを待つ間は休む
    constexpr UBaseType_t kPrio = 8;
#else
    constexpr UBaseType_t kPrio = 5;
#endif
    // Opus の符号化（complexity 5）で 24 KB のうち 23.5 KB まで使った（空き 728 B、2026-12-11）。スタックは PSRAM なので広げる
    xTaskCreatePinnedToCoreWithCaps(task, "stt", 40960, nullptr, kPrio, &s_task, 1, MALLOC_CAP_SPIRAM);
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
    s_on = false;   // 聞き終わった印を戻す（残すと、会話の voice_stt(true) が「もう聞いている」と思って何もしない）
    s_src = nullptr, s_test = false, s_result = -1, s_stage = 0;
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
