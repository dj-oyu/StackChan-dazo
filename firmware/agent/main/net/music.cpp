#include "net/music.h"
#include <atomic>
#include <stdio.h>
#include <string.h>
#include "draw.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

static const char *TAG = "music", *NOTE = "sc";
static constexpr size_t kBodyMax = 24 * 1024, kChunk = 4096;   // 歌詞と説明は、合わせて 4096 字まで
static constexpr int64_t kRefusedUs = 6 * 1000 * 1000, kMadeUs = 180LL * 1000 * 1000, kGapUs = 30 * 1000 * 1000, kTurnUs = 60 * 1000 * 1000;
static char s_key[128], s_url[160];
static char *s_body, *s_next;               // 通信のタスクが頼んでいる中身 / 次に頼む中身。入れ替えるときは s_lock を取る
static size_t s_len, s_next_len;
static SemaphoreHandle_t s_lock;
static TaskHandle_t s_task;
static std::atomic<bool> s_busy, s_stop, s_sounding;   // 頼んでから受け取り終わるまで / 今のはもう要らない / 曲が届き始めた
static std::atomic<bool> s_queued;          // s_next に、次の頼みがある
static std::atomic<const char *> s_why;     // できなかった訳
static int64_t s_asked;                     // 0 でなければ、断られるかを待っている

static void load() {
    static bool done;
    if (done) return;
    done = true;
    nvs_handle_t h;
    if (nvs_open("sc", NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof s_url;
    if (nvs_get_str(h, "music_url", s_url, &n) != ESP_OK) s_url[0] = '\0';
    n = sizeof s_key;
    if (nvs_get_str(h, "music_key", s_key, &n) != ESP_OK) s_key[0] = '\0';
    n = sizeof s_key;
    if (!s_key[0] && nvs_get_str(h, "stt_key", s_key, &n) != ESP_OK) s_key[0] = '\0';
    nvs_close(h);
    ESP_LOGI(TAG, "曲を作る Space: %s", !s_url[0] ? "頼む先がないので使わない" : !s_key[0] ? "鍵がないので使わない" : "使う");
}

bool music_ready() {
    load();
    return s_key[0] && s_url[0] && draw_song_ready();
}

void music_quiet() {   // Producer が鳴らし始める。作りかけの曲は要らない
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_stop = true, s_queued = false;
    xSemaphoreGive(s_lock);
}

static const char *const kTurn = "曲を作るサーバーが、まだ前の曲を作っているよ。少し待って、もう一度頼んでね。";

static const char *refusal(int status) {
    switch (status) {
    case 401: case 403: case 404: return "曲を作るサーバーの、鍵か場所の設定が合っていないみたい。";
    case 409: return kTurn;
    case 422: return "曲の頼み方がうまく伝わらなかった。";
    case 429: return "今日使える分の曲作りは、もう使い切ったみたい。";
    case 502: case 503: case 504: return "曲を作るサーバーが、まだ起きている途中だよ。数分たったら、もう一度頼んでね。";
    default: return "曲を作るサーバーで、うまくいかなかった。";
    }
}

static const char *const kNoAnswer = "曲を作るサーバーにつながらなかった。";
static const char *const kCut = "曲が途中で届かなくなった。";

// 頼んで、届いた分から画面へ流す。だめなら、その訳
static const char *make(esp_http_client_handle_t h, char *buf) {
    if (esp_http_client_open(h, (int)s_len) != ESP_OK) return kNoAnswer;
    for (size_t at = 0; at < s_len;) {
        const int w = esp_http_client_write(h, s_body + at, (int)(s_len - at));
        if (w <= 0) return kNoAnswer;
        at += (size_t)w;
    }
    esp_http_client_set_timeout_ms(h, 3000);   // 待つのを小さく区切り、止めてと言われたらやめる
    const int64_t t0 = esp_timer_get_time();
    int64_t got = -ESP_ERR_HTTP_EAGAIN;
    while (!s_stop && got == -ESP_ERR_HTTP_EAGAIN && esp_timer_get_time() - t0 < kMadeUs) got = esp_http_client_fetch_headers(h);
    if (s_stop) return nullptr;
    if (got < 0) return kNoAnswer;
    const int status = esp_http_client_get_status_code(h);
    if (status != 200) {   // 返事の中身は、ログに出さない
        ESP_LOGW(NOTE, "曲を作れなかった（HTTP %d）", status);
        return refusal(status);
    }
    size_t total = 0;
    uint32_t id = 0;
    int64_t last = esp_timer_get_time();
    for (;;) {
        const int n = esp_http_client_read(h, buf, total ? (int)kChunk : 512);
        if (s_stop) {
            if (total) draw_song_end(id);   // 次の曲に替えるときは、届いた所までは鳴らしておく
            return nullptr;
        }
        const int64_t now = esp_timer_get_time();
        if (n == -ESP_ERR_HTTP_EAGAIN && now - last < kGapUs) continue;
        if (n <= 0) break;
        last = now;
        if (!total) {
            if (!(id = draw_song_start())) return "曲を置く場所が足りなかった。";
            s_sounding = true;
            ESP_LOGI(NOTE, "曲が届き始めた（頼んでから %d 秒）", (int)((now - t0) / 1000000));
        }
        total += (size_t)n;
        if (!draw_song_put(id, buf, (size_t)n)) return s_stop ? nullptr : "曲を鳴らす画面が、受け取らなくなった。";
    }
    const bool whole = esp_http_client_is_complete_data_received(h);
    if (total) draw_song_end(id);   // 途中で切れても、届いた所までは鳴らす
    ESP_LOGI(TAG, "曲を%s受け取った（%u KB、%d 秒）", whole ? "全部" : "途中まで", (unsigned)(total / 1024), (int)((esp_timer_get_time() - t0) / 1000000));
    return whole && total ? nullptr : kCut;
}

static bool take() {   // 次の頼みを取る。なければ、手が空いたことにする
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool on = s_queued;
    if (on) {
        char *const was = s_body;
        s_body = s_next, s_next = was, s_len = s_next_len;
        s_stop = s_sounding = false, s_why = nullptr;
    }
    s_queued = false, s_busy = on;
    xSemaphoreGive(s_lock);
    return on;
}

static void task(void *) {
    char *buf = (char *)heap_caps_malloc(kChunk, MALLOC_CAP_SPIRAM);
    int64_t since = 0;   // 0 でなければ、前の曲が片付くのを待って、同じものを頼み直している
    for (;;) {
        if (!since)
            while (!take()) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        esp_http_client_config_t c = {};
        c.url = s_url;
        c.method = HTTP_METHOD_POST;
        c.crt_bundle_attach = esp_crt_bundle_attach;
        c.timeout_ms = 15000;
        c.buffer_size = 2048;
        esp_http_client_handle_t h = buf ? esp_http_client_init(&c) : nullptr;
        const char *why = kNoAnswer;
        if (h) {
            static char auth[160];
            snprintf(auth, sizeof auth, "Bearer %s", s_key);
            esp_http_client_set_header(h, "Authorization", auth);
            esp_http_client_set_header(h, "Content-Type", "application/json");
            why = make(h, buf);
            esp_http_client_cleanup(h);
        }
        // Space は、やめた曲の初めの音ができるまで次を受けない
        if (!since) since = esp_timer_get_time();
        const bool again = why == kTurn && esp_timer_get_time() - since < kTurnUs;
        for (int i = 0; again && !s_stop && i < 30; i++) vTaskDelay(pdMS_TO_TICKS(100));
        if (again && !s_stop) continue;
        since = 0;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (why && !s_stop) s_why = why;
        xSemaphoreGive(s_lock);
    }
}

MusicResult music_call(const js_val *input, char *why, size_t n) {
    if (!input) {   // 断られたかを見る
        if (const char *bad = s_why.exchange(nullptr)) return s_asked = 0, snprintf(why, n, "%s", bad), MUSIC_BAD;
        const bool sounding = s_sounding && !s_queued;
        if (!sounding && s_busy && esp_timer_get_time() - s_asked < kRefusedUs) return MUSIC_WAIT;
        s_asked = 0;
        snprintf(why, n, sounding ? "曲が鳴り始めた。" : "曲を作り始めた。できしだい、画面のスピーカーで鳴り始める（30 秒から 1 分半ほどあと）。まだ鳴っていない。");
        return MUSIC_OK;
    }
    int64_t volume;
    const bool louder = js_int(js_get(*input, "volume"), &volume), make = js_str(js_get(*input, "caption"), nullptr, 0) > 0;
    if (!draw_song_ready()) return snprintf(why, n, "曲を鳴らす画面がつながっていない。"), MUSIC_BAD;
    if (js_is_true(js_get(*input, "stop"))) {
        const bool making = s_busy;
        if (s_lock) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_stop = true, s_queued = false;
            xSemaphoreGive(s_lock);
        }
        const bool on = draw_song_stop();
        return snprintf(why, n, on ? "曲を止めた。" : making ? "曲を作るのをやめた。" : "鳴っている曲はない。"), MUSIC_OK;
    }
    if (louder) draw_song_volume((int)(volume < 0 ? 0 : volume > 100 ? 100 : volume));
    if (!make) return snprintf(why, n, louder ? "音量を変えた。" : "caption か volume か stop のどれかが要る。"), louder ? MUSIC_OK : MUSIC_BAD;
    if (!music_ready()) return snprintf(why, n, "曲を作るサーバーの設定がない。"), MUSIC_BAD;
    if (song_lyrics_forgotten(*input)) return snprintf(why, n, "歌詞がないので、まだ頼んでいない。歌のある曲なら lyrics に歌詞を全部書き、歌のない曲なら caption に instrumental と書いて、もう一度呼ぶ。"), MUSIC_BAD;
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_body) s_body = (char *)heap_caps_malloc(kBodyMax, MALLOC_CAP_SPIRAM);
    if (!s_next) s_next = (char *)heap_caps_malloc(kBodyMax, MALLOC_CAP_SPIRAM);
    // TLS の握手は 6〜7 KB ほどスタックを使う。flash に書かないので PSRAM に置く。声（コア 1）を待たせないよう、コア 0 の低い優先度で
    if (!s_task && s_lock && s_body && s_next) xTaskCreatePinnedToCoreWithCaps(task, "music", 12288, nullptr, 3, &s_task, 0, MALLOC_CAP_SPIRAM);
    if (!s_task || input->n > kBodyMax) return snprintf(why, n, "曲を頼む文が長すぎるか、置き場が足りない。"), MUSIC_BAD;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_next, input->p, s_next_len = input->n);   // 引数は Space の受ける形と同じ。volume と stop は読み飛ばされる
    s_queued = s_busy = s_stop = true, s_why = nullptr;   // 作りかけの曲があれば、やめて替える
    xSemaphoreGive(s_lock);
    s_asked = esp_timer_get_time();
    ESP_LOGI(NOTE, "曲を頼む（歌詞 %d バイト）", (int)js_str(js_get(*input, "lyrics"), nullptr, 0));
    xTaskNotifyGive(s_task);
    return MUSIC_WAIT;
}

const char *music_trouble() {
    if (s_asked && esp_timer_get_time() - s_asked < 2 * kRefusedUs) return nullptr;   // 頼んだ側が見ている（会話が途中で終わると、見に来ないまま過ぎる）
    return s_why.exchange(nullptr);
}
