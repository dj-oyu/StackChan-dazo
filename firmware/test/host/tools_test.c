// zclaw の道具（agent/components/zclaw/zc_tools.c の表と、上流の tools_memory.c・tools_cron.c・cron.c）のテスト。
// 道具ごとに、正しい引数と違う引数を、にせの cJSON（zc_cjson.c）で読んで渡す。NVS はこのファイルの中の表、時計は PC のもの。
// FreeRTOS と esp_err.h・esp_log.h は、zclaw の PC のテスト用のもの（agent/zclaw/test/host）を借りる
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "cron.h"
#include "esp_netif_sntp.h"
#include "jscan.h"
#include "memory.h"
#include "nvs.h"
#include "tools.h"

static int g_fail, g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { if (g_fail++ < 30) { \
    printf("FAIL line %d: %s | ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } } while (0)

// ---------- NVS の代わり ----------
typedef struct { char ns[16], key[16]; int type; size_t len; char data[600]; } slot_t;
static slot_t s_nvs[64];
static char s_open[8][16];
static uint32_t s_opened;

static slot_t *slot(nvs_handle_t h, const char *key, bool make) {
    slot_t *free_slot = NULL;
    for (slot_t *s = s_nvs; s < s_nvs + 64; s++) {
        if (s->type && strcmp(s->ns, s_open[h]) == 0 && strcmp(s->key, key) == 0) return s;
        if (!s->type && !free_slot) free_slot = s;
    }
    if (!make || !free_slot || strlen(key) > 15) return NULL;
    strcpy(free_slot->ns, s_open[h]);
    strcpy(free_slot->key, key);
    return free_slot;
}
esp_err_t nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *h) {
    bool has = false;
    for (int i = 0; i < 64; i++) has |= s_nvs[i].type && strcmp(s_nvs[i].ns, ns) == 0;
    if (!has && mode == NVS_READONLY) return ESP_ERR_NVS_NOT_FOUND;   // 本物も、まだない名前空間は読むだけでは開けない
    *h = s_opened++ % 8;
    strcpy(s_open[*h], ns);
    return ESP_OK;
}
void nvs_close(nvs_handle_t h) { (void)h; }
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; return ESP_OK; }
static esp_err_t nvs_get(nvs_handle_t h, const char *key, int type, void *out, size_t *len) {
    slot_t *s = slot(h, key, false);
    if (!s || s->type != type) return ESP_ERR_NVS_NOT_FOUND;
    if (*len < s->len) return ESP_ERR_NVS_INVALID_LENGTH;
    memcpy(out, s->data, *len = s->len);
    return ESP_OK;
}
static esp_err_t nvs_set(nvs_handle_t h, const char *key, int type, const void *value, size_t len) {
    slot_t *s = len <= sizeof s->data ? slot(h, key, true) : NULL;
    if (!s) return ESP_FAIL;
    s->type = type;
    memcpy(s->data, value, s->len = len);
    return ESP_OK;
}
esp_err_t nvs_get_str(nvs_handle_t h, const char *key, char *out, size_t *len) { return nvs_get(h, key, NVS_TYPE_STR, out, len); }
esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *len) { return nvs_get(h, key, NVS_TYPE_BLOB, out, len); }
esp_err_t nvs_set_str(nvs_handle_t h, const char *key, const char *value) { return nvs_set(h, key, NVS_TYPE_STR, value, strlen(value) + 1); }
esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *value, size_t len) { return nvs_set(h, key, NVS_TYPE_BLOB, value, len); }
esp_err_t nvs_erase_key(nvs_handle_t h, const char *key) {
    slot_t *s = slot(h, key, false);
    if (!s) return ESP_ERR_NVS_NOT_FOUND;
    s->type = 0;
    return ESP_OK;
}
static esp_err_t find_from(slot_t *s, const char *ns, int type, nvs_iterator_t *it) {
    for (; s < s_nvs + 64; s++)
        if (s->type == type && strcmp(s->ns, ns) == 0) { *it = (nvs_iterator_t)s; return ESP_OK; }
    *it = NULL;
    return ESP_ERR_NVS_NOT_FOUND;
}
esp_err_t nvs_entry_find_in_handle(nvs_handle_t h, nvs_type_t type, nvs_iterator_t *it) { return find_from(s_nvs, s_open[h], type, it); }
esp_err_t nvs_entry_next(nvs_iterator_t *it) { slot_t *s = (slot_t *)*it; return find_from(s + 1, s->ns, s->type, it); }
esp_err_t nvs_entry_info(nvs_iterator_t it, nvs_entry_info_t *info) {
    slot_t *s = (slot_t *)it;
    strcpy(info->namespace_name, s->ns);
    strcpy(info->key, s->key);
    info->type = (nvs_type_t)s->type;
    return ESP_OK;
}
void nvs_release_iterator(nvs_iterator_t it) { (void)it; }
static const char *raw(const char *ns, const char *key) {   // NVS の中身をじかに見る
    for (int i = 0; i < 64; i++)
        if (s_nvs[i].type && strcmp(s_nvs[i].ns, ns) == 0 && strcmp(s_nvs[i].key, key) == 0) return s_nvs[i].data;
    return NULL;
}

// ---------- ほかの代わり ----------
static void (*s_sync)(struct timeval *tv);
esp_err_t esp_netif_sntp_init(const esp_sntp_config_t *config) { s_sync = config->sync_cb; return ESP_OK; }
// tools_common.c の GPIO の検査が呼ぶ（GPIO の道具は表にないので、実機ではリンクのときに消える）
bool gpio_policy_pin_is_allowed(int pin) { (void)pin; return false; }
bool gpio_policy_pin_forbidden_hint(int pin, char *result, size_t result_len) { (void)pin; (void)result; (void)result_len; return false; }

// ---------- 道具を呼ぶ ----------
static _Alignas(16) char s_json[8192];
static char s_result[512];   // 実機と同じ大きさ（TOOL_RESULT_BUF_SIZE）
static bool call(const char *tool, const char *json) {
    size_t n = strlen(json);
    memset(s_json, '"', sizeof s_json);
    memcpy(s_json, json, n);
    cJSON *in = cJSON_ParseWithLength(s_json, n);
    memset(s_result, 0, sizeof s_result);
    bool ok = in && tools_execute(tool, in, s_result, sizeof s_result);
    cJSON_Delete(in);
    return ok;
}
#define HAS(s) (strstr(s_result, s) != NULL)
#define IS(s) (strcmp(s_result, s) == 0)
#define OK(tool, json, want) CHECK(call(tool, json) && want, "%s %s -> %s", tool, json, s_result)
#define NG(tool, json, want) CHECK(!call(tool, json) && want, "%s %s -> %s", tool, json, s_result)

static void test_table(void) {
    static const char *const WANT[] = {"memory_set", "memory_get", "memory_list", "memory_delete", "cron_set", "cron_list", "cron_delete",
                                       "get_time", "set_timezone", "get_timezone", "robot_motion", "robot_outfit"};
    int n = 0;
    const tool_def_t *t = tools_get_all(&n);
    tools_init();
    CHECK(n == 12, "%d", n);
    for (int i = 0; i < n && i < 12; i++) {   // 名前と順番。スキーマは JSON のオブジェクトで、type が object
        size_t len = strlen(t[i].input_schema_json);
        memcpy(s_json, t[i].input_schema_json, len);
        js_val schema = js_parse(s_json, len);
        CHECK(strcmp(t[i].name, WANT[i]) == 0 && t[i].description[0] && t[i].execute, "%s", t[i].name);
        CHECK(js_str_eq(js_get(schema, "type"), "object") && js_type(js_get(schema, "properties")) == JS_OBJ, "%s", t[i].input_schema_json);
    }
    NG("gpio_write", "{\"pin\":2,\"state\":1}", IS("Unknown tool: gpio_write"));
    NG("set_persona", "{\"persona\":\"witty\"}", IS("Unknown tool: set_persona"));
    NG("robot_motion", "{\"motion\":\"nod\"}", HAS("not connected"));
    NG("robot_outfit", "{\"outfit\":\"suit\"}", HAS("not connected"));
}

static void test_memory(void) {
    char v[600];
    OK("memory_list", "{}", IS("No stored keys"));
    OK("memory_set", "{\"key\":\"u_name\",\"value\":\"たろう\"}", IS("Saved: u_name = たろう"));
    OK("memory_set", "{\"VALUE\":\"a\\\"b\\n\\u3042\",\"Key\":\"u_esc\"}", IS("Saved: u_esc = a\"b\nあ"));   // 名前は大文字小文字を区別しない
    CHECK(raw("zclaw", "u_name") && strcmp(raw("zclaw", "u_name"), "たろう") == 0 && !raw("sc", "u_name"), "u_ の鍵は zclaw の名前空間");
    CHECK(raw("zclaw", "u_esc") && strcmp(raw("zclaw", "u_esc"), "a\"b\nあ") == 0, "エスケープを直して保存");
    OK("memory_get", "{\"key\":\"u_name\"}", IS("u_name = たろう"));
    OK("memory_get", "{\"key\":\"u_none\"}", IS("Key 'u_none' not found"));
    NG("memory_set", "{}", HAS("'key' required"));
    NG("memory_set", "{\"key\":5,\"value\":\"x\"}", HAS("'key' required"));
    NG("memory_set", "{\"key\":\"u_a\"}", HAS("'value' required"));
    NG("memory_set", "{\"key\":\"u_a\",\"value\":5}", HAS("'value' required"));
    NG("memory_set", "{\"key\":\"name\",\"value\":\"x\"}", HAS("must start with 'u_'"));
    NG("memory_set", "{\"key\":\"api_key\",\"value\":\"x\"}", HAS("must start with 'u_'"));
    NG("memory_set", "{\"key\":\"u_bad-key\",\"value\":\"x\"}", HAS("alphanumeric"));
    NG("memory_set", "{\"key\":\"u_23456789abcdef\",\"value\":\"x\"}", HAS("key max 15"));
    NG("memory_set", "{\"key\":\"\",\"value\":\"x\"}", HAS("empty key"));
    NG("memory_set", "{\"key\":\"u_a\",\"value\":\"a\\u0001b\"}", HAS("invalid character"));
    char big[700] = "{\"key\":\"u_big\",\"value\":\"";
    memset(big + strlen(big), 'x', 513);
    strcat(big, "\"}");
    NG("memory_set", big, HAS("string too long"));
    big[strlen(big) - 3] = 0;   // 512 バイトは入る
    strcat(big, "\"}");
    OK("memory_set", big, HAS("Saved: u_big = xxx"));
    CHECK(memory_get("u_big", v, sizeof v) && strlen(v) == 512, "%u", (unsigned)strlen(v));
    NG("memory_get", "{}", HAS("'key' required"));
    NG("memory_get", "{\"key\":\"tg_token\"}", HAS("must start with 'u_'"));
    NG("memory_get", "[\"u_name\"]", HAS("'key' required"));
    // 設定（"sc"）と、zclaw の名前空間にある u_ でない鍵は、一覧に出ない
    CHECK(memory_set("api_key", "secret") == ESP_OK && raw("sc", "llm_key") && memory_get("api_key", v, sizeof v) && strcmp(v, "secret") == 0, "api_key");
    CHECK(memory_set("tg_chat_id", "42") == ESP_OK && raw("sc", "tg_chat") && memory_set("rl_daily", "3") == ESP_OK && raw("sc", "rl_daily"), "sc");
    CHECK(memory_set("wifi_ssid", "x") == ESP_ERR_NOT_FOUND && !memory_get("wifi_ssid", v, sizeof v), "使わない設定");
    CHECK(memory_get("llm_backend", v, sizeof v) && strcmp(v, "anthropic") == 0 && memory_delete("wifi_pass") == ESP_ERR_NOT_FOUND, "llm_backend");
    nvs_handle_t h;
    nvs_open("zclaw", NVS_READWRITE, &h);
    nvs_set_str(h, "boot_count", "9");
    OK("memory_list", "{}", IS("Stored keys: u_name, u_esc, u_big"));
    OK("memory_delete", "{\"key\":\"u_name\"}", IS("Deleted: u_name"));
    OK("memory_delete", "{\"key\":\"u_name\"}", IS("Key not found: u_name"));
    NG("memory_delete", "{\"key\":\"boot_count\"}", HAS("must start with 'u_'"));
    NG("memory_delete", "{\"key\":null}", HAS("'key' required"));
    OK("memory_list", "{}", IS("Stored keys: u_esc, u_big"));
    CHECK(raw("zclaw", "boot_count") && raw("sc", "llm_key"), "ほかの鍵は残る");
}

static void test_time(void) {
    CHECK(cron_init() == ESP_OK && s_sync, "cron_init");
    OK("get_timezone", "{}", IS("Timezone: JST-9 (JST)"));   // 既定は日本時間（patches/zclaw.patch）
    OK("get_time", "{}", IS("Time not synced (no NTP). Configured TZ=JST-9 (JST)"));
    s_sync(NULL);
    int y, mo, d, hh, mm, ss;
    char tail[32];
    OK("get_time", "{}", sscanf(s_result, "%d-%d-%d %d:%d:%d %31[^\n]", &y, &mo, &d, &hh, &mm, &ss, tail) == 7 && strcmp(tail, "JST (TZ=JST-9)") == 0);
    NG("set_timezone", "{}", HAS("'timezone' required"));
    NG("set_timezone", "{\"timezone\":9}", HAS("'timezone' required"));
    NG("set_timezone", "{\"timezone\":\"  \"}", HAS("non-empty"));
    NG("set_timezone", "{\"timezone\":\"Asia/Tokyo\"}", HAS("not recognized"));
    NG("set_timezone", "{\"timezone\":\"J S T\"}", HAS("must not contain spaces"));
    OK("set_timezone", "{\"timezone\":\" utc \"}", HAS("Timezone set to UTC0 (UTC). Current local time: "));
    CHECK(raw("sc", "timezone") && strcmp(raw("sc", "timezone"), "UTC0") == 0, "タイムゾーンは設定（sc）に残す");
    CHECK(cron_init() == ESP_OK, "cron_init");   // 起動し直しても残っている
    OK("get_timezone", "{}", IS("Timezone: UTC0 (UTC)"));
    OK("set_timezone", "{\"timezone\":\"JST-9\"}", HAS("Timezone set to JST-9 (JST)"));
}

static void test_cron(void) {
    OK("cron_list", "{}", IS("[]"));
    OK("cron_set", "{\"type\":\"periodic\",\"interval_minutes\":30,\"action\":\"水を飲むように言う\"}", IS("Created schedule #1: every 30 min → 水を飲むように言う"));
    OK("cron_set", "{\"type\":\"daily\",\"hour\":7,\"minute\":5,\"action\":\"say \\\"hi\\\"\\n\"}", IS("Created schedule #2: daily at 07:05 JST → say \"hi\"\n"));
    OK("cron_set", "{\"type\":\"once\",\"delay_minutes\":5.9,\"action\":\"c\"}", IS("Created schedule #3: once in 5 min → c"));   // 小数は切り捨て（本物と同じ）
    OK("cron_set", "{\"type\":\"daily\",\"hour\":23,\"action\":\"d\"}", IS("Created schedule #4: daily at 23:00 JST → d"));
    OK("cron_list", "{}", IS("[{\"id\":1,\"type\":\"periodic\",\"interval_minutes\":30,\"action\":\"水を飲むように言う\",\"enabled\":true,\"timezone\":\"JST-9\",\"timezone_abbrev\":\"JST\"},"
                             "{\"id\":2,\"type\":\"daily\",\"time\":\"07:05\",\"action\":\"say \\\"hi\\\"\\n\",\"enabled\":true,\"timezone\":\"JST-9\",\"timezone_abbrev\":\"JST\"},"
                             "{\"id\":3,\"type\":\"once\",\"delay_minutes\":5,\"action\":\"c\",\"enabled\":true,\"timezone\":\"JST-9\",\"timezone_abbrev\":\"JST\"},"
                             "{\"id\":4,\"type\":\"daily\",\"time\":\"23:00\",\"action\":\"d\",\"enabled\":true,\"timezone\":\"JST-9\",\"timezone_abbrev\":\"JST\"}]"));
    NG("cron_set", "{}", HAS("'type' required"));
    NG("cron_set", "{\"type\":\"periodic\",\"interval_minutes\":30}", HAS("'action' required"));
    NG("cron_set", "{\"type\":\"weekly\",\"action\":\"a\"}", HAS("type must be"));
    NG("cron_set", "{\"type\":\"periodic\",\"action\":\"a\"}", HAS("'interval_minutes' required"));
    NG("cron_set", "{\"type\":\"periodic\",\"interval_minutes\":\"30\",\"action\":\"a\"}", HAS("'interval_minutes' required"));
    NG("cron_set", "{\"type\":\"periodic\",\"interval_minutes\":0,\"action\":\"a\"}", HAS("1-1440"));
    NG("cron_set", "{\"type\":\"periodic\",\"interval_minutes\":1441,\"action\":\"a\"}", HAS("1-1440"));
    NG("cron_set", "{\"type\":\"periodic\",\"interval_minutes\":1e10,\"action\":\"a\"}", HAS("1-1440"));   // int の上限で止まる
    NG("cron_set", "{\"type\":\"daily\",\"action\":\"a\"}", HAS("'hour' required"));
    NG("cron_set", "{\"type\":\"daily\",\"hour\":24,\"action\":\"a\"}", HAS("hour 0-23"));
    NG("cron_set", "{\"type\":\"daily\",\"hour\":7,\"minute\":60,\"action\":\"a\"}", HAS("minute 0-59"));
    NG("cron_set", "{\"type\":\"daily\",\"hour\":7,\"minute\":\"x\",\"action\":\"a\"}", HAS("'minute' must be a number"));
    NG("cron_set", "{\"type\":\"once\",\"delay_minutes\":0,\"action\":\"a\"}", HAS("1-1440"));
    NG("cron_set", "{\"type\":\"once\",\"action\":\"a\\u0002\",\"delay_minutes\":1}", HAS("invalid character"));
    char big[600] = "{\"type\":\"once\",\"delay_minutes\":1,\"action\":\"";
    memset(big + strlen(big), 'a', 257);
    strcat(big, "\"}");
    NG("cron_set", big, HAS("string too long"));
    OK("cron_delete", "{\"id\":2}", IS("Deleted schedule #2"));
    OK("cron_delete", "{\"id\":2}", IS("Schedule #2 not found"));
    NG("cron_delete", "{}", HAS("'id' required"));
    NG("cron_delete", "{\"id\":\"1\"}", HAS("'id' required"));
    OK("cron_delete", "{\"id\":1}", IS("Deleted schedule #1"));
    OK("cron_delete", "{\"id\":3}", IS("Deleted schedule #3"));
    CHECK(cron_init() == ESP_OK, "cron_init");   // 起動し直しても、予約は NVS（zc_cron）から戻る
    OK("cron_list", "{}", IS("[{\"id\":4,\"type\":\"daily\",\"time\":\"23:00\",\"action\":\"d\",\"enabled\":true,\"timezone\":\"JST-9\",\"timezone_abbrev\":\"JST\"}]"));
    // いちばん大きい一覧: 16 件、action は 255 バイト、タイムゾーンは 63 バイト。にせの cJSON の置き場に入る
    char tz[80] = "{\"timezone\":\"";
    static _Alignas(16) char list[16384];
    memset(tz + strlen(tz), 'Z', 63);
    strcat(tz, "\"}");
    OK("set_timezone", tz, HAS("Timezone set to ZZZ"));
    big[strlen(big) - 4] = 0;   // 255 バイト
    strcat(big, "\"}");
    for (int i = 0; i < 15; i++) OK("cron_set", big, HAS("Created schedule #"));
    NG("cron_set", big, IS("Error: no free schedule slots"));
    OK("cron_list", "{}", strlen(s_result) == 511 && strncmp(s_result, "[{\"id\":1,\"type\":\"once\"", 22) == 0);   // 道具の結果は 512 バイトで切れる（上流のまま）
    memset(list, '"', sizeof list);
    cron_list(list, sizeof list);
    js_val all = js_parse(list, strlen(list));
    CHECK(js_count(all) == 16 && strlen(list) > 6000, "%d 件 %u バイト", js_count(all), (unsigned)strlen(list));
    OK("set_timezone", "{\"timezone\":\"JST-9\"}", HAS("JST"));
}

int main(void) {
    test_table();
    test_memory();
    test_time();
    test_cron();
    printf("tools_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail != 0;
}
