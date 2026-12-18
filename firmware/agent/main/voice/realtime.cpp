// Realtime の声の会話（OpenAI Realtime API。実機だけ）。WebSocket（TLS）で api.openai.com につなぎ、
// 音は G.711 μ-law・8 kHz で行き来する（形の変換は voice/rt.cpp）。仕様の Talk の間だけ動く（mode.cpp が voice_realtime で切り替える）。
//   聞く: マイク（16 kHz）→ 8 kHz → μ-law → 100 ms ごとに input_audio_buffer.append。話し終わりはサーバーが決めて返事を作る。
//         半二重。応答中は録音を止め、最後の書き込みが終わってから 400 ms 待つ。
//   喋る: 届いた音を PSRAM の輪にためて鳴らす。返事の途中に顔をタッチされたら黙る（voice_rt_barge）
// 鍵は NVS "sc" の oai_key（agent/provision.ps1 で書く）。ログにも画面にも出さない
#include <fcntl.h>
#include <math.h>
#include <string.h>
#include "devices/devices.h"
#include "devices/audio_memory.h"
#include <new>
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "voice/rt.h"
#include "voice/voice.h"

static const char *TAG = "rt";
static constexpr char kHost[] = "api.openai.com";
static constexpr char kPath[] = "/v1/realtime?model=gpt-realtime-2.1-mini";
static constexpr char kVoice[] = "marin";
static constexpr char kInstructions[] =
    "あなたはスタックチャンという、机の上の小さなロボット。日本語で、やさしく、短く（1〜2 文で）話す。";
static constexpr int kFrame = 320;              // マイクから 1 回に読む数（16 kHz の 20 ms）
static constexpr size_t kSend = 800;            // 1 回に送る音（8 kHz の 100 ms）
static constexpr size_t kRx = 128 * 1024;       // 受けたフレームをためる（返事の音の 1 かたまりが入る大きさ）
static constexpr size_t kTx = 4096;
static constexpr uint32_t kRing = 1u << 17;     // 返事の音（8 kHz で約 16 秒）
static constexpr int kPlay = 160;               // スピーカーに 1 回で送る数（20 ms）
static constexpr int64_t kQuietUs = 30LL * 1000 * 1000;   // これだけ話しかけられなければ会話を終える
static constexpr int64_t kSetupUs = 10LL * 1000 * 1000;   // つないでから設定が通るまで待つ時間

static TaskHandle_t s_task;
static QueueHandle_t s_events;
static volatile bool s_want, s_running, s_barge;
static volatile float s_level;
// 確保は最初の 1 回だけ（PSRAM）。会話のたびに使い回す
static uint8_t *s_rx, *s_tx, *s_g711;
static_assert(kRing * sizeof(int16_t) <= sizeof audio_memory.output.pcm);
static size_t s_rx_n;
static char s_key[256];                         // 鍵。voice_realtime(true) が呼んだタスクで NVS から読み（rt のスタックは PSRAM なので flash を読めない）、要求を作ったら消す
// 返事の音の輪。書くのは rt のタスク、鳴らすのは再生のタスク（DMA を切らさないよう、送受信とは別に回す。切れるとプツプツ鳴り、エコーの参照もずれる）
static std::atomic<uint32_t> s_head, s_tail, s_cut;  // 書いたところ / 鳴らしたところ / ここまで捨てる（rt が返事を取り消したとき）
static TaskHandle_t s_player;

static void post(VoiceRt e) {
    uint8_t v = (uint8_t)e;
    xQueueSend(s_events, &v, 0);
}

// 送り切るまで書く（つなぎ口はブロックしない）。2 秒書けなければ切れたとみなす
static bool write_all(esp_tls_t *tls, const uint8_t *p, size_t n) {
    int64_t until = esp_timer_get_time() + 2000 * 1000;
    while (n > 0) {
        ssize_t w = esp_tls_conn_write(tls, p, n);
        if (w > 0) { p += w, n -= (size_t)w; continue; }
        if (w != ESP_TLS_ERR_SSL_WANT_WRITE && w != ESP_TLS_ERR_SSL_WANT_READ) return false;
        if (esp_timer_get_time() > until) return false;
        vTaskDelay(1);
    }
    return true;
}

// s_tx + 14 に書いた中身 n バイトを、頭をつけ、マスクして送る
static bool send_frame(esp_tls_t *tls, int op, size_t n) {
    uint8_t head[14];
    uint32_t mask = esp_random();
    size_t h = rt_ws_head(head, op, n, mask);
    uint8_t *p = s_tx + 14 - h;
    memcpy(p, head, h);
    rt_ws_mask(s_tx + 14, n, mask);
    return write_all(tls, p, h + n);
}

static bool send_text(esp_tls_t *tls, int32_t n) { return n > 0 && send_frame(tls, RT_WS_TEXT, (size_t)n); }

static bool load_key(char *key, size_t cap) {
    nvs_handle_t h;
    if (nvs_open("sc", NVS_READONLY, &h) != ESP_OK) return false;
    bool ok = nvs_get_str(h, "oai_key", key, &cap) == ESP_OK && key[0];
    nvs_close(h);
    return ok;
}

// TLS でつなぎ、WebSocket に切り替える。うまくいけば、つなぎ口をブロックしないものにして返す
static esp_tls_t *open_ws() {
    char *key = s_key;   // 鍵のない要求は送らない
    if (!key[0]) {
        ESP_LOGE(TAG, "OpenAI の鍵がない（agent/provision.ps1 で oai_key を書く）");
        return nullptr;
    }
    esp_tls_cfg_t cfg = {};
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.timeout_ms = 10000;
    esp_tls_t *tls = esp_tls_init();
    if (!tls || esp_tls_conn_new_sync(kHost, sizeof kHost - 1, 443, &cfg, tls) != 1) {
        ESP_LOGE(TAG, "%s につなげない", kHost);
        memset(key, 0, sizeof s_key);
        if (tls) esp_tls_conn_destroy(tls);
        return nullptr;
    }
    uint8_t nonce[16];
    char nonce64[25] = {};
    esp_fill_random(nonce, sizeof nonce);
    rt_b64(nonce, sizeof nonce, nonce64);
    int n = rt_ws_request((char *)s_tx, kTx, kHost, kPath, nonce64, key);
    memset(key, 0, sizeof s_key);
    bool ok = n > 0 && write_all(tls, s_tx, (size_t)n);
    memset(s_tx, 0, kTx);   // 鍵の入った要求を残さない
    int end = -1;
    s_rx_n = 0;
    while (ok && end < 0 && s_rx_n < 4096) {
        ssize_t r = esp_tls_conn_read(tls, s_rx + s_rx_n, 4096 - s_rx_n);
        if (r <= 0) { ok = false; break; }
        s_rx_n += (size_t)r;
        end = rt_ws_head_end((const char *)s_rx, s_rx_n);
    }
    if (ok && end > 0) {
        s_rx[end - 1] = 0;
        ok = rt_ws_accepted((const char *)s_rx);
        if (!ok) ESP_LOGE(TAG, "受け入れられなかった: %.*s", (int)strcspn((const char *)s_rx, "\r"), (const char *)s_rx);
        memmove(s_rx, s_rx + end, s_rx_n - end);   // 続けて届いたフレーム
        s_rx_n -= end;
    }
    int fd = -1;
    if (ok && end > 0 && esp_tls_get_conn_sockfd(tls, &fd) == ESP_OK) {
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        return tls;
    }
    esp_tls_conn_destroy(tls);
    return nullptr;
}

// 返事の音（base64 の μ-law）を輪に足す。入りきらない分は捨てる
static void add_audio(const RtMsg &m) {
    int n = rt_unb64(m.s, m.n, s_g711, kRx / 2);
    if (n < 0) { ESP_LOGW(TAG, "音を読めない（%u 字）", (unsigned)m.n); return; }
    if (s_head - s_tail + (uint32_t)n > kRing) { ESP_LOGW(TAG, "返事の音が輪に入りきらない"); n = (int)(kRing - (s_head - s_tail)); }
    uint32_t h = s_head;
    for (int i = 0; i < n; i++) audio_memory.output.pcm[h++ % kRing] = rt_unulaw(s_g711[i]);
    s_head = h;   // 書き終えてから見せる（再生のタスクが読む）
}

// 会話 1 回分。終わり方を返す
struct Talk {
    bool ready;      // 設定が通った
    bool mic;        // マイクをつけている（聞いている）
    bool replying;   // 返事を作っている・鳴らしている
    bool done;       // サーバーは返事を作り終えた
    bool quiet;      // 話しかけられないので、終わりたいと知らせた
    int64_t heard;   // 最後に話しかけられた（か、聞き始めた）時刻
    int64_t hushed;  // 返事をやめた（鳴らし終えた・タッチで止めた）時刻
};

static bool listen(Talk &t, bool on) {
    if (t.mic == on) return true;
    if (on) new (&audio_memory.input) AudioMemory::Input;
    if (!devices_mic(on)) return false;
    t.mic = on;
    if (on) t.heard = esp_timer_get_time();
    return true;
}

static void discard() {
    s_cut = s_head.load();
    while (s_tail != s_head) vTaskDelay(1);
}

static bool on_message(esp_tls_t *tls, Talk &t, char *json, size_t n) {
    RtMsg m;
    switch (rt_read(json, n, &m)) {
    case RT_M_SESSION:
        if (!t.ready) { t.ready = true; post(VRT_CONNECTED); }
        break;
    case RT_M_SPEECH:   // 話し始めた。返事の途中なら、サーバーが返事を取り消すので、鳴らすのをやめる
        t.heard = esp_timer_get_time();
        ESP_LOGI(TAG, "話し始めた（サーバーの判定）%s", t.replying ? "。返事をやめる" : "");
        if (t.replying) { t.replying = false, discard(); t.hushed = esp_timer_get_time(); post(VRT_BARGED); }
        break;
    case RT_M_RESPONSE:
        if (!listen(t, false)) return false;
        discard();
        new (&audio_memory.output) AudioMemory::Output;
        t.replying = true, t.done = false;
        post(VRT_RESPONDING);
        break;
    case RT_M_AUDIO: if (t.replying) add_audio(m); break;
    case RT_M_TEXT: ESP_LOGI(TAG, "返事: %.*s", (int)m.n, m.s); break;
    case RT_M_DONE: t.done = true; break;
    case RT_M_ERROR:
        ESP_LOGE(TAG, "エラー: %.*s", (int)m.n, m.s ? m.s : "");
        return t.ready;   // 設定が通る前のエラーは、つなげなかったことにする
    case RT_M_OTHER: break;
    }
    return true;
}

// 届いたものを読み、そろったフレームを全部さばく。切れたら false
static bool pump(esp_tls_t *tls, Talk &t) {
    for (;;) {
        ssize_t r = s_rx_n < kRx ? esp_tls_conn_read(tls, s_rx + s_rx_n, kRx - s_rx_n) : 0;
        if (r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE) break;
        if (r <= 0) { ESP_LOGW(TAG, "つながりが切れた（%d）", (int)r); return false; }
        s_rx_n += (size_t)r;
        RtFrame f;
        int got;
        while ((got = rt_ws_parse(s_rx, s_rx_n, kRx - 16, &f)) == 1) {
            uint8_t *p = s_rx + f.head;
            if (f.op == RT_WS_CLOSE) { ESP_LOGW(TAG, "サーバーが閉じた"); return false; }
            if (f.op == RT_WS_PING && f.len <= kTx - 14) { memcpy(s_tx + 14, p, f.len); if (!send_frame(tls, RT_WS_PONG, f.len)) return false; }
            if (f.op == RT_WS_TEXT && f.fin) {
                char keep = (char)p[f.len];
                p[f.len] = 0;
                if (!on_message(tls, t, (char *)p, f.len)) return false;
                p[f.len] = (uint8_t)keep;
            } else if (f.op == RT_WS_TEXT || f.op == RT_WS_CONT) {
                ESP_LOGW(TAG, "分かれたメッセージは読まない（%u B）", (unsigned)f.len);
            }
            size_t used = f.head + f.len;
            memmove(s_rx, s_rx + used, s_rx_n - used);
            s_rx_n -= used;
        }
        if (got < 0) { ESP_LOGE(TAG, "読めないフレーム"); return false; }
    }
    return true;
}

// 聞いている間: 20 ms 分を読んで 8 kHz の μ-law にし、100 ms たまったら送る
static bool send_mic(esp_tls_t *tls, RtDown &down, size_t &have) {
    EXT_RAM_BSS_ATTR static int16_t pcm[kFrame], half[kFrame / 2];
    EXT_RAM_BSS_ATTR static uint8_t out[kSend + kFrame / 2];
    int n = devices_mic_read(pcm, kFrame) & ~1;
    int m = rt_down(down, pcm, n, half);
    for (int i = 0; i < m; i++) out[have++] = rt_ulaw(half[i]);
    if (have < kSend) return true;
    size_t len = have;
    have = 0;
    return send_text(tls, rt_append((char *)s_tx + 14, kTx - 14, out, len));
}

// 再生のタスク: 輪から 20 ms 分ずつ鳴らす（DMA が埋まっていれば devices_play が待つ）。声の大きさも覚える（口の開き具合）
static void player(void *) {
    static int16_t chunk[kPlay];
    for (;;) {
        uint32_t cut = s_cut, tail = s_tail;
        if ((int32_t)(cut - tail) > 0) { tail = cut; s_tail = cut; }
        uint32_t have = s_head - tail;
        if (have == 0) { s_level = 0; vTaskDelay(pdMS_TO_TICKS(10)); continue; }
        int n = have < (uint32_t)kPlay ? (int)have : kPlay;
        float sq = 0;
        for (int i = 0; i < n; i++) chunk[i] = (int16_t)(audio_memory.output.pcm[(tail + i) % kRing] / 2), sq += (float)chunk[i] * chunk[i];
        devices_play(8000, chunk, n);   // 半分の大きさで（振幅 4000 を超えるとスピーカーが線形でなくなる）
        s_tail = tail + n;
        float lv = sqrtf(sq / n) / 32768.0f * 10.0f;   // 半分で鳴らす分を戻す
        s_level = lv > 1 ? 1 : lv;
    }
}

static VoiceRt talk() {
    esp_tls_t *tls = open_ws();
    if (!tls) return VRT_FAILED;
    ESP_LOGI(TAG, "つないだ。内蔵の空き %u B（最大 %u B）", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    Talk t = {};
    RtDown down;
    rt_down_reset(down);
    size_t have = 0;
    int64_t start = esp_timer_get_time();
    bool ok = send_text(tls, rt_session((char *)s_tx + 14, kTx - 14, kInstructions, kVoice));
    while (ok && s_want) {
        ok = pump(tls, t);
        if (!ok) break;
        int64_t now = esp_timer_get_time();
        if (!t.ready && now - start > kSetupUs) { ESP_LOGE(TAG, "設定が通らない"); ok = false; break; }
        if (s_barge) {   // タッチで黙らせた: 返事を取り消す（声で割り込んだときは、もう返事をしていない）
            s_barge = false;
            if (t.replying) ok = send_text(tls, rt_cancel((char *)s_tx + 14, kTx - 14));
            discard();
            t.replying = false, t.hushed = now = esp_timer_get_time();
        }
        if (t.replying && t.done && s_head == s_tail) t.replying = false, t.heard = t.hushed = now, post(VRT_DONE);   // 鳴らし終えた。黙っている時間は、ここから数える
        if (rt_mic_allowed(t.ready, t.replying, s_head == s_tail, now - t.hushed)) {
            if (!t.mic) { rt_down_reset(down); have = 0; }
            ok = ok && listen(t, true) && send_mic(tls, down, have);
        }
        else vTaskDelay(pdMS_TO_TICKS(10));
        if (t.mic && !t.replying && !t.quiet && now - t.heard > kQuietUs) { t.quiet = true; post(VRT_QUIET); }
    }
    listen(t, false);
    discard();
    esp_tls_conn_destroy(tls);
    if (!s_want) return VRT_NONE;
    return t.ready ? VRT_DROPPED : VRT_FAILED;
}

static void task(void *) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (s_want) {
            VoiceRt end = VRT_FAILED;
            if (audio_gate.take()) {
                end = talk();
                audio_gate.release();
            }
            if (end != VRT_NONE) post(end);
        }
        s_running = false;
    }
}

void voice_realtime(bool on) {
    ESP_LOGI("dev", "realtime=%d", on);
    if (!s_task) {
        s_events = xQueueCreate(8, 1);
        s_rx = (uint8_t *)heap_caps_aligned_alloc(16, kRx + 16, MALLOC_CAP_SPIRAM);   // jscan は 16 バイトの切り上げまで読む
        s_tx = (uint8_t *)heap_caps_malloc(kTx, MALLOC_CAP_SPIRAM);
        s_g711 = (uint8_t *)heap_caps_malloc(kRx / 2, MALLOC_CAP_SPIRAM);
        if (!s_events || !s_rx || !s_tx || !s_g711 ||
            xTaskCreatePinnedToCoreWithCaps(player, "rt_play", 3072, nullptr, 6, &s_player, 0, MALLOC_CAP_SPIRAM) != pdPASS ||
            xTaskCreatePinnedToCoreWithCaps(task, "rt", 8192, nullptr, 6, &s_task, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
            ESP_LOGE(TAG, "Realtime の作業領域がない");
            s_task = nullptr;
            return;
        }
    }
    if (on) {
        while (s_running) vTaskDelay(pdMS_TO_TICKS(10));
        xQueueReset(s_events);
        if (!load_key(s_key, sizeof s_key)) s_key[0] = 0;
        s_barge = false;
        s_want = true;
        s_running = true;
        xTaskNotifyGive(s_task);
        return;
    }
    s_want = false;   // マイクとつなぎ口を返し終えるまで待つ（次の持ち主に作業領域を渡すため）
    while (s_running) vTaskDelay(pdMS_TO_TICKS(10));
}

int voice_rt_event() {
    uint8_t v = VRT_NONE;
    if (s_events) xQueueReceive(s_events, &v, 0);
    return v;
}

void voice_rt_barge() { s_barge = true; }
float voice_rt_level() { return s_level; }
