#include "zclaw.h"
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "http_gate.h"
#include "llm.h"
#include "memory.h"
#include "messages.h"
#include "nvs.h"
#include "nvs_keys.h"
#include "ratelimit.h"
#include "telegram.h"

_Static_assert(ZCLAW_TEXT_MAX == CHANNEL_RX_BUF_SIZE, "patches/zclaw.patch が当たっていない");

// ---------- zclaw の代わり: 設定の読み書き（memory.c）----------
// ほかの設定と同じ NVS の "sc" に置く（net.cpp）。使わない設定は「ない」と答える
static const char *nvs_key(const char *key) {
    if (strcmp(key, NVS_KEY_API_KEY) == 0) return "llm_key";
    if (strcmp(key, NVS_KEY_TG_CHAT_ID) == 0) return "tg_chat";
    if (strcmp(key, NVS_KEY_TG_TOKEN) == 0 || strncmp(key, "rl_", 3) == 0) return key;
    return NULL;
}

bool memory_get(const char *key, char *value, size_t n) {
    if (strcmp(key, NVS_KEY_LLM_BACKEND) == 0) return strlcpy(value, "anthropic", n) < n;
    const char *k = nvs_key(key);
    nvs_handle_t h;
    if (!k || nvs_open("sc", NVS_READONLY, &h) != ESP_OK) return false;
    esp_err_t err = nvs_get_str(h, k, value, &n);
    nvs_close(h);
    return err == ESP_OK && value[0];
}

esp_err_t memory_set(const char *key, const char *value) {
    const char *k = nvs_key(key);
    nvs_handle_t h;
    esp_err_t err = k ? nvs_open("sc", NVS_READWRITE, &h) : ESP_ERR_NOT_FOUND;
    if (err != ESP_OK) return err;
    err = nvs_set_str(h, k, value);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

// ---------- zclaw の代わり: 同時に 1 つしか通信しないための鍵（http_gate.c）----------
// Telegram は受けるのを待つ間（最大 30 秒）これを持つので、そのままだと返事がその間送れない。
// TLS のバッファは PSRAM にあり、同時に通信できるので、鍵はかけない
esp_err_t http_gate_init(void) { return ESP_OK; }
bool http_gate_acquire(const char *owner, TickType_t ticks) {
    (void)owner;
    (void)ticks;
    return true;
}
void http_gate_release(void) {}

// ---------- 口 ----------
static QueueHandle_t s_in;
static const char *TAG = "zclaw";
static bool s_has_key, s_bad_key;   // s_bad_key: 鍵に使えない文字（見えない字・空白・日本語など）が入っている

void zclaw_init(void) {
    esp_log_level_set("telegram", ESP_LOG_ERROR);   // 低い段階のログには、メッセージの文や相手の番号が出る
    char key[LLM_API_KEY_BUF_SIZE];
    s_has_key = memory_get(NVS_KEY_API_KEY, key, sizeof key);
    for (const char *p = key; s_has_key && *p; p++) s_bad_key |= *p <= ' ' || *p > '~';
    memset(key, 0, sizeof key);
    if (s_bad_key) ESP_LOGE(TAG, "Claude の鍵に、使えない文字が入っている。入れ直す");
    llm_init();
    ratelimit_init();
}

const char *zclaw_model(void) { return llm_get_model(); }

zclaw_result_t zclaw_ask(const char *request, char *buf, size_t n, int *status) {
    *status = -1;
    if (!s_has_key) return ZCLAW_NO_KEY;
    if (s_bad_key) {   // 送らずに、間違った鍵と同じに扱う
        *status = 401;
        return ZCLAW_DONE;
    }
    char reason[96];
    if (!ratelimit_check(reason, sizeof reason)) return ZCLAW_LIMIT;
    esp_err_t err = llm_request(request, buf, n);
    *status = llm_last_status();
    if (err == ESP_OK) ratelimit_record_request();
    if (err == ESP_ERR_NO_MEM && *status == 200) return ZCLAW_TOO_LARGE;
    return *status < 0 ? ZCLAW_NO_REPLY : ZCLAW_DONE;
}

bool zclaw_listen(void) {
    if (telegram_init() != ESP_OK) return false;
    s_in = xQueueCreateWithCaps(4, sizeof(channel_msg_t), MALLOC_CAP_SPIRAM);
    return s_in && telegram_start(s_in, NULL) == ESP_OK;
}

bool zclaw_receive(char *text) {
    channel_msg_t m;
    if (!s_in || xQueueReceive(s_in, &m, 0) != pdTRUE) return false;
    memcpy(text, m.text, ZCLAW_TEXT_MAX);
    return true;
}

bool zclaw_send(const char *text) { return telegram_send(text) == ESP_OK; }
