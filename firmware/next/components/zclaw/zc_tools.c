// zclaw の道具の表（上流の tools.c・builtin_tools.def の代わり。口は tools.h のまま）と、設定と記憶の読み書き（memory.c の代わり）。
// 表を自分で持つので、上流で道具が増えても勝手には入らない（docs/zclaw-boundary.md の 2.3・5 章）。
// 人格・GPIO・I2C・DHT・診断・OTA の道具は入れない。ユーザーの道具（Lua）は段 8。PC のテストは test/host/tools_test.c
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "memory.h"
#include "memory_keys.h"
#include "nvs.h"
#include "nvs_keys.h"
#include "tools.h"
#include "tools_handlers.h"

// ---------- 設定と記憶の読み書き ----------
// 設定は、ほかの設定と同じ NVS の "sc" に置く（net.cpp）。使わない設定は「ない」と答える。
// Claude の記憶（u_ で始まる鍵）は、zclaw の名前空間にそのまま置く。一覧（tools_memory.c）がそこを直接開くから
static const char *nvs_key(const char *key, const char **ns) {
    bool user = memory_keys_is_user_key(key);
    *ns = user ? NVS_NAMESPACE : "sc";
    if (strcmp(key, NVS_KEY_API_KEY) == 0) return "llm_key";
    if (strcmp(key, NVS_KEY_TG_CHAT_ID) == 0) return "tg_chat";
    if (user || strcmp(key, NVS_KEY_TG_TOKEN) == 0 || strcmp(key, NVS_KEY_TIMEZONE) == 0 || strncmp(key, "rl_", 3) == 0) return key;
    return NULL;
}

bool memory_get(const char *key, char *value, size_t n) {
    if (strcmp(key, NVS_KEY_LLM_BACKEND) == 0) return snprintf(value, n, "anthropic") < (int)n;
    const char *ns, *k = nvs_key(key, &ns);
    nvs_handle_t h;
    if (!k || nvs_open(ns, NVS_READONLY, &h) != ESP_OK) return false;
    esp_err_t err = nvs_get_str(h, k, value, &n);
    nvs_close(h);
    return err == ESP_OK && value[0];
}

static esp_err_t nvs_write(const char *key, const char *value) {   // value が NULL なら消す
    const char *ns, *k = nvs_key(key, &ns);
    nvs_handle_t h;
    esp_err_t err = k ? nvs_open(ns, NVS_READWRITE, &h) : ESP_ERR_NOT_FOUND;
    if (err != ESP_OK) return err;
    err = value ? nvs_set_str(h, k, value) : nvs_erase_key(h, k);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

esp_err_t memory_set(const char *key, const char *value) { return nvs_write(key, value); }
esp_err_t memory_delete(const char *key) { return nvs_write(key, NULL); }

// ---------- 道具の表 ----------
// ロボットの動きと着替えは、まだ体につないでいない（つなぐのは段 5）。呼ばれたら、つながっていないと答える
static bool robot_not_connected(const cJSON *input, char *result, size_t result_len) {
    (void)input;
    snprintf(result, result_len, "Error: robot is not connected yet");
    return false;
}

#define STR(name) "\"" name "\":{\"type\":\"string\"}"
#define INT(name) "\"" name "\":{\"type\":\"integer\"}"
#define OBJ(props, required) "{\"type\":\"object\",\"properties\":{" props "},\"required\":[" required "]}"
#define NO_ARGS "{\"type\":\"object\",\"properties\":{}}"

static const tool_def_t TOOLS[] = {
    {"memory_set", "ユーザーについて覚えておくことを、本体に保存する。key は u_ で始まる英数字と _ で 15 文字まで、value は 512 バイトまで。",
     OBJ(STR("key") "," STR("value"), "\"key\",\"value\""), tools_memory_set_handler},
    {"memory_get", "保存した値を読む。", OBJ(STR("key"), "\"key\""), tools_memory_get_handler},
    {"memory_list", "保存してある key の一覧。", NO_ARGS, tools_memory_list_handler},
    {"memory_delete", "保存した値を消す。", OBJ(STR("key"), "\"key\""), tools_memory_delete_handler},
    {"cron_set", "あとで自分に届く用事を予約する。periodic は interval_minutes 分ごと、daily は毎日 hour 時 minute 分、once は delay_minutes 分後に 1 回。"
                 "action は、そのときにすることを書いた文。",
     OBJ("\"type\":{\"type\":\"string\",\"enum\":[\"periodic\",\"daily\",\"once\"]}," INT("interval_minutes") "," INT("delay_minutes") ","
         INT("hour") "," INT("minute") "," STR("action"), "\"type\",\"action\""), tools_cron_set_handler},
    {"cron_list", "予約の一覧。", NO_ARGS, tools_cron_list_handler},
    {"cron_delete", "予約を消す。id は cron_list で分かる。", OBJ(INT("id"), "\"id\""), tools_cron_delete_handler},
    {"get_time", "本体の今の日時。", NO_ARGS, tools_get_time_handler},
    {"set_timezone", "本体のタイムゾーンを変える。POSIX の書き方で渡す（日本は JST-9）。", OBJ(STR("timezone"), "\"timezone\""), tools_set_timezone_handler},
    {"get_timezone", "本体のタイムゾーン。", NO_ARGS, tools_get_timezone_handler},
    {"robot_motion", "顔や首を動かす。", OBJ(STR("motion"), "\"motion\""), robot_not_connected},
    {"robot_outfit", "服を着替える。", OBJ(STR("outfit"), "\"outfit\""), robot_not_connected},
};
#define TOOL_COUNT ((int)(sizeof TOOLS / sizeof TOOLS[0]))

void tools_init(void) {}

const tool_def_t *tools_get_all(int *count) {
    *count = TOOL_COUNT;
    return TOOLS;
}

bool tools_execute(const char *name, const cJSON *input, char *result, size_t result_len) {
    for (int i = 0; i < TOOL_COUNT; i++)
        if (strcmp(TOOLS[i].name, name) == 0) return TOOLS[i].execute(input, result, result_len);
    snprintf(result, result_len, "Unknown tool: %s", name);
    return false;
}
