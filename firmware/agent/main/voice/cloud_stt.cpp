// 文字起こしをクラウドで（Kanaria v1.0 を動かす、Hugging Face の非公開 Space。ESP-Mosaico だけ）。
// 聞き終えた 1 発話（16 kHz の int16）を POST /stt に送り、返ってきた JSON の text を使う。届かなければ本体のかな（Ralomi）のまま。
// 鍵は NVS "sc" の stt_key（Hugging Face のトークン。その Space を読むだけのもの）、送り先は stt_url（Space の POST /stt の URL）。
// どちらも agent/provision.ps1 で書く。コードには載せない（リポジトリは公開）。鍵も URL もログにも画面にも出さない。
// 接続（TLS）は 1 つを使い回す。毎回つなぎ直すと TLS の握手だけで 1.1〜2.2 秒かかった（2026-12-11）。
// 話し始めたら別のタスクが GET / でつないでおき（cloud_stt_warm）、聞き終わったら同じ接続で POST /stt を送る。
// 切れていれば（Space が閉じた・間が空いた）1 回だけつなぎ直す
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "voice/cloud_stt.h"

static const char *TAG = "stt_cloud";
static char s_key[128], s_url[160];
static bool s_loaded;

static void load() {
    if (s_loaded) return;
    s_loaded = true;
    nvs_handle_t h;
    if (nvs_open("sc", NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof s_key;
    if (nvs_get_str(h, "stt_key", s_key, &n) != ESP_OK) s_key[0] = '\0';
    n = sizeof s_url;
    if (nvs_get_str(h, "stt_url", s_url, &n) != ESP_OK) s_url[0] = '\0';
    nvs_close(h);
    ESP_LOGI(TAG, "クラウドの文字起こし: %s", s_key[0] && s_url[0] ? "使う" : !s_key[0] ? "鍵がないので使わない" : "送り先がないので使わない");
}

static bool has_ip() {
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip;
    return sta && esp_netif_get_ip_info(sta, &ip) == ESP_OK && ip.ip.addr != 0;
}

bool cloud_stt_ready() {
    load();
    return s_key[0] && s_url[0] && has_ip();   // 鍵と送り先があり、IP が取れている
}

// JSON の "key":"..." を out に写す（\" \\ \n \uXXXX を戻す）。見つからなければ false
static bool json_str(const char *js, const char *key, char *out, size_t cap) {
    char pat[32];
    snprintf(pat, sizeof pat, "\"%s\":\"", key);
    const char *p = strstr(js, pat);
    if (!p || cap == 0) return false;
    p += strlen(pat);
    size_t o = 0;
    for (; *p && *p != '"'; p++) {
        unsigned c = (unsigned char)*p;
        if (c == '\\' && p[1]) {
            p++;
            if (*p == 'n') c = '\n';
            else if (*p == 'u' && p[1] && p[2] && p[3] && p[4]) {
                char hex[5] = {p[1], p[2], p[3], p[4], 0};
                c = (unsigned)strtoul(hex, nullptr, 16);
                p += 4;
                char u[3];
                int k = c < 0x80 ? (u[0] = (char)c, 1)
                        : c < 0x800 ? (u[0] = (char)(0xc0 | c >> 6), u[1] = (char)(0x80 | (c & 0x3f)), 2)
                                    : (u[0] = (char)(0xe0 | c >> 12), u[1] = (char)(0x80 | ((c >> 6) & 0x3f)), u[2] = (char)(0x80 | (c & 0x3f)), 3);
                if (o + k >= cap) break;
                memcpy(out + o, u, k), o += k;
                continue;
            } else c = (unsigned char)*p;   // \" \\ \/
        }
        if (o + 1 >= cap) break;
        out[o++] = (char)c;
    }
    out[o] = '\0';
    return true;
}

static float json_num(const char *js, const char *key) {
    char pat[32];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    const char *p = strstr(js, pat);
    return p ? strtof(p + strlen(pat), nullptr) : -1;
}

static esp_http_client_handle_t s_h;
static SemaphoreHandle_t s_lock;   // s_h を使うのは 1 つずつ（前もってつなぐタスクと、文字起こしのタスク）
static TaskHandle_t s_warm_task;
static bool s_alive;               // 前の返事が keep-alive で、接続が開いたまま（のはず）
static char s_base[160];           // s_url の、パスを / にしたもの（GET / で Space の様子を聞く）

// 接続（s_h）を作る。作れなければ false（s_lock を持って呼ぶ）
static bool handle() {
    if (s_h) return true;
    esp_http_client_config_t cfg = {};
    cfg.url = s_url;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.timeout_ms = 15000;
    cfg.keep_alive_enable = true;   // TCP の keepalive（Wi-Fi の向こうで切れたのに気づくため）
    s_h = esp_http_client_init(&cfg);
    if (!s_h) return false;
    static char auth[160];
    snprintf(auth, sizeof auth, "Bearer %s", s_key);
    esp_http_client_set_header(s_h, "Authorization", auth);
    const char *p = strstr(s_url, "://");
    p = p ? strchr(p + 3, '/') : nullptr;
    snprintf(s_base, sizeof s_base, "%.*s/", p ? (int)(p - s_url) : (int)strlen(s_url), s_url);
    return true;
}

// 返事の本文を最後まで読む（読み残すと、同じ接続で次の頼みを送れない）。返すのは読んだバイト数
static int read_all(char *buf, int cap) {
    int got = 0, r;
    char skip[256];
    while ((r = esp_http_client_read(s_h, got < cap - 1 ? buf + got : skip, got < cap - 1 ? cap - 1 - got : (int)sizeof skip)) > 0)
        if (got < cap - 1) got += r;
    buf[got] = '\0';
    return got;
}

// 1 回頼む（GET なら body なし）。送る前に切れていたと分かれば、つなぎ直して 1 回だけやり直す。
// 返すのは HTTP の状態（届かなければ 0）。connect_ms に、送り始めるまでの時間を入れる
static int request(esp_http_client_method_t method, const char *url, const void *body, int bytes, char *resp, int cap, int64_t t0,
                   CloudSttStats *st) {
    for (int attempt = 0; attempt < 2; attempt++) {
        esp_http_client_set_url(s_h, url);
        esp_http_client_set_method(s_h, method);
        esp_err_t err = esp_http_client_open(s_h, bytes);
        if (st) st->connect_ms = (int)((esp_timer_get_time() - t0) / 1000);
        int left = bytes;
        const char *p = (const char *)body;
        while (err == ESP_OK && left > 0) {
            int w = esp_http_client_write(s_h, p, left > 4096 ? 4096 : left);
            if (w <= 0) break;
            p += w, left -= w;
        }
        if (st) st->upload_ms = (int)((esp_timer_get_time() - t0) / 1000) - st->connect_ms;
        if (err == ESP_OK && left == 0 && esp_http_client_fetch_headers(s_h) >= 0) {
            int status = esp_http_client_get_status_code(s_h);
            if (status > 0) {
                read_all(resp, cap);
                s_alive = esp_http_client_is_persistent_connection(s_h);
                if (!s_alive) esp_http_client_close(s_h);
                return status;
            }
        }
        // 切れていた（前の接続を Space が閉じていた）か、つながらない。閉じて、もう 1 回だけ新しくつなぐ
        ESP_LOGW(TAG, "%s: %s（残り %d バイト）%s", method == HTTP_METHOD_GET ? "GET" : "POST", esp_err_to_name(err), left,
                 attempt ? "。やめる" : "。つなぎ直す");
        esp_http_client_close(s_h);
        s_alive = false;
        if (st) st->retried = true;
    }
    return 0;
}

static void warm_task(void *) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (!cloud_stt_ready() || xSemaphoreTake(s_lock, 0) != pdTRUE) continue;   // 送っている最中なら、もうつながっている
        int64_t t0 = esp_timer_get_time();
        char resp[256];
        int status = handle() ? request(HTTP_METHOD_GET, s_base, nullptr, 0, resp, sizeof resp, t0, nullptr) : 0;
        xSemaphoreGive(s_lock);
        ESP_LOGI(TAG, "前もってつないだ: HTTP %d、%d ms", status, (int)((esp_timer_get_time() - t0) / 1000));
    }
}

void cloud_stt_warm() {
    if (!cloud_stt_ready()) return;
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    // TLS の握手は 6〜7 KB ほどスタックを使う。PSRAM に置く。文字起こし（コア 1）と別のコア 0 で
    if (!s_warm_task && s_lock) xTaskCreatePinnedToCoreWithCaps(warm_task, "stt_warm", 12288, nullptr, 5, &s_warm_task, 0, MALLOC_CAP_SPIRAM);
    if (s_warm_task) xTaskNotifyGive(s_warm_task);
}

bool cloud_stt(const void *body_in, int bytes, const char *ctype, float gain_db, char *out, size_t cap, CloudSttStats *st) {
    *st = {};
    if (!cloud_stt_ready() || bytes <= 0) return false;
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    int64_t t0 = esp_timer_get_time();
    if (!s_lock || xSemaphoreTake(s_lock, pdMS_TO_TICKS(15000)) != pdTRUE) return false;   // 前もってつないでいる最中なら、終わるのを待つ
    bool ok = false;
    if (handle()) {
        st->reused = s_alive;
        char gain[16];
        snprintf(gain, sizeof gain, "%.1f", gain_db);
        esp_http_client_set_header(s_h, "Content-Type", ctype);
        esp_http_client_set_header(s_h, "X-Gain-Db", gain);
        char body[1024];
        st->status = request(HTTP_METHOD_POST, s_url, body_in, bytes, body, sizeof body, t0, st);
        esp_http_client_delete_header(s_h, "Content-Type");
        esp_http_client_delete_header(s_h, "X-Gain-Db");
        if (st->status == 200 && json_str(body, "text", out, cap)) {
            st->server_ms = (int)json_num(body, "server_ms");
            ok = true;
        } else if (st->status) {
            ESP_LOGW(TAG, "status %d: %.200s", st->status, body);
        }
        if (st->retried) st->reused = false;
    }
    xSemaphoreGive(s_lock);
    st->total_ms = (int)((esp_timer_get_time() - t0) / 1000);
    st->bytes = bytes;
    return ok;
}
