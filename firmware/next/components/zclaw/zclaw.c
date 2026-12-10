#include "zclaw.h"
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "agent.h"
#include "http_gate.h"
#include "llm.h"
#include "local_admin.h"
#include "memory.h"
#include "messages.h"
#include "nvs_keys.h"
#include "ratelimit.h"
#include "telegram.h"
#include "tools.h"
#include "user_tools.h"
#include "zc_agent.h"

_Static_assert(ZCLAW_TEXT_MAX == CHANNEL_RX_BUF_SIZE, "patches/zclaw.patch が当たっていない");

// 設定の読み書き（memory.c の代わり）は zc_tools.c にある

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

// ---------- zclaw の代わり: 本体にない USB の管理コマンド（local_admin.c）と、ユーザーの道具（user_tools.c。段 8 まで空）----------
bool local_admin_is_command(const char *message) {
    (void)message;
    return false;
}
bool local_admin_handle_command(const char *message, char *result, size_t result_len, local_admin_action_t *action_out) {
    (void)message;
    if (result_len) result[0] = '\0';
    *action_out = LOCAL_ADMIN_ACTION_NONE;
    return false;
}
void local_admin_perform_action(local_admin_action_t action) { (void)action; }
const user_tool_t *user_tools_find(const char *name) {
    (void)name;
    return NULL;
}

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

// ---------- エージェント（agent.c のループ。docs/zclaw-boundary.md の 2 章・6 章）----------
_Static_assert(ZC_FROM_USB == (int)MSG_SOURCE_CHANNEL && ZC_FROM_TELEGRAM == (int)MSG_SOURCE_TELEGRAM && ZC_FROM_CRON == (int)MSG_SOURCE_CRON &&
               ZC_FROM_VOICE == (int)MSG_SOURCE_VOICE && ZC_FROM_KEYBOARD == (int)MSG_SOURCE_KEYBOARD, "zc_source_t は message_source_t と同じ値にする");
enum { kChatBytes = 256 * 1024, kReplyBytes = 128 * 1024, kTextBytes = 16 * 1024 };   // 16 の倍数（jscan の 4.7）
zc_agent_t zc_agent;
static QueueHandle_t s_turns;   // zclaw の入力キュー。入れるのは zclaw_submit だけ（Telegram と定期実行は、手前のキューを通す）
static channel_msg_t *s_msg;    // キューに入れる 1 通を作る場所（大きいので、スタックに置かない）
static uint32_t s_turn;         // 最後に渡したターンの番号

static bool tool_at(int i, const char **name, const char **description, const char **schema) {
    int n;
    const tool_def_t *t = tools_get_all(&n);
    if (i >= n) return false;
    *name = t[i].name;
    *description = t[i].description;
    *schema = t[i].input_schema_json;
    return true;
}

bool zclaw_start(const zc_hooks_t *hooks) {
    if (s_turns) return true;
    // 置き場は、ここで 1 回だけ取る（4.1）。返事の文の置き場は、2 つの会話で共用する
    Chat *chat = heap_caps_calloc(2, sizeof(Chat), MALLOC_CAP_SPIRAM);
    char *text = heap_caps_calloc(1, kTextBytes, MALLOC_CAP_SPIRAM), *buf[2];
    for (int i = 0; i < 2; i++) buf[i] = heap_caps_aligned_alloc(16, kChatBytes, MALLOC_CAP_SPIRAM);
    zc_agent.reply = heap_caps_aligned_alloc(16, kReplyBytes, MALLOC_CAP_SPIRAM);
    zc_agent.reply_cap = kReplyBytes;
    s_msg = heap_caps_calloc(1, sizeof *s_msg, MALLOC_CAP_SPIRAM);
    QueueHandle_t q = xQueueCreateWithCaps(INPUT_QUEUE_LENGTH, sizeof(channel_msg_t), MALLOC_CAP_SPIRAM);
    if (!chat || !text || !buf[0] || !buf[1] || !zc_agent.reply || !s_msg || !q) {
        ESP_LOGE(TAG, "エージェントの置き場を取れない");
        return false;
    }
    for (int i = 0; i < 2; i++) {
        chat_init(&chat[i], NULL, llm_get_model(), buf[i], kChatBytes, text, kTextBytes);
        chat[i].tool_at = tool_at;
        zc_agent.chat[i] = &chat[i];
    }
    zc_agent.hooks = *hooks;
    esp_log_level_set("agent", ESP_LOG_WARN);   // 低い段階のログには、会話の文が出る
    if (agent_start(q, NULL, NULL) != ESP_OK) return false;
    s_turns = q;
    return true;
}

uint32_t zclaw_submit(zc_source_t source, const char *text) {
    if (!s_turns) return 0;
    size_t n = chat_chunk(text, sizeof s_msg->text - 1);   // 長すぎる文は、字の境目で切る
    memcpy(s_msg->text, text, n);
    s_msg->text[n] = '\0';
    s_msg->source = (message_source_t)source;
    s_msg->chat_id = 0;
    s_msg->turn = s_turn + 1;
    if (xQueueSend(s_turns, s_msg, 0) != pdTRUE) return 0;
    return ++s_turn;
}

void zclaw_cancel(uint32_t turn) { agent_cancel(turn); }
