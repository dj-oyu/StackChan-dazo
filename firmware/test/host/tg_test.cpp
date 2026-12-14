// Telegram の JSON（agent/components/zclaw/tg_json.c）のテスト。cJSON を答え合わせの相手にする。
//   getUpdates: でたらめな返事を cJSON で作り（整形あり・なし）、1 件ずつ取り出したものを cJSON の木と比べる
//   sendMessage: 本文が cJSON_PrintUnformatted とバイトまで同じか
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include "cJSON.h"
#include "tg_json.h"

static int g_fail, g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { if (g_fail++ < 30) { \
    printf("FAIL line %d: %s | ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint64_t s_rng = 0x243F6A8885A308D3ull;
static uint32_t rnd() { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17; return (uint32_t)(s_rng >> 32); }
static uint32_t rn(uint32_t n) { return rnd() % n; }

// 返事を、揃った置き場に置く（jscan の 4.7）。後ろは紛らわしい字で埋め、長さだけで読むことを確かめる
alignas(16) static char s_body[1 << 18];
static const char *place(const std::string &b) {
    memset(s_body, '"', sizeof s_body);
    memcpy(s_body, b.data(), b.size());
    return s_body;
}
static tg_updates_t begin(const std::string &b, js_iter *it) { return tg_updates_begin(place(b), b.size(), it); }
static std::string text_of(js_val v) {
    static char t[8192];
    int32_t n = js_str(v, t, sizeof t);
    return n < 0 ? std::string("<none>") : std::string(t, (size_t)n);
}

static std::string rstr() {
    static const char *U8[] = {"あ", "é", "😀", "漢"};
    std::string s;
    for (int n = (int)rn(24); n > 0; n--) {
        uint32_t r = rn(8);
        if (r == 0) s += (char)(1 + rn(31));
        else if (r == 1) s += "\"\\/\x7f"[rn(4)];
        else if (r == 2) s += U8[rn(4)];
        else s += (char)(0x20 + rn(0x5f));
    }
    return s;
}
static double rid() { return (double)((((uint64_t)rnd() << 32) | rnd()) % 999999999999999ull) * (rn(4) ? 1 : -1); }

// でたらめな 1 件。期待する答えも決める（整数でない数は、id として受け取らない）
static cJSON *gen_update(tg_update_t *want, std::string *want_text) {
    *want = {};
    *want_text = "";
    if (rn(12) == 0) return rn(2) ? cJSON_CreateNumber(7) : cJSON_CreateString("x");   // オブジェクトでない
    cJSON *u = cJSON_CreateObject();
    switch (rn(6)) {
    case 0: break;
    case 1: cJSON_AddStringToObject(u, "update_id", "5"); break;
    case 2: cJSON_AddNumberToObject(u, "update_id", 1.5); break;
    default: { double id = std::fabs(rid()); cJSON_AddNumberToObject(u, "update_id", id); want->has_id = true; want->update_id = (int64_t)id; }
    }
    if (rn(3)) cJSON_AddNumberToObject(u, "date", 1733300000);
    uint32_t m = rn(8);
    if (m == 0) return u;
    if (m == 1) { cJSON_AddStringToObject(u, "message", "hi"); return u; }
    cJSON *msg = cJSON_AddObjectToObject(u, "message");
    cJSON_AddNumberToObject(msg, "message_id", rn(1000));
    if (rn(2)) {
        cJSON *from = cJSON_AddObjectToObject(msg, "from");
        cJSON_AddNumberToObject(from, "id", 111);
        cJSON_AddStringToObject(from, "first_name", rstr().c_str());
        cJSON_AddItemToObject(from, "is_bot", cJSON_CreateFalse());
    }
    bool chat_ok = false;
    int64_t chat_id = 0;
    switch (rn(6)) {
    case 0: break;
    case 1: cJSON_AddNumberToObject(msg, "chat", 3); break;
    case 2: { cJSON *c = cJSON_AddObjectToObject(msg, "chat"); cJSON_AddStringToObject(c, "id", "12"); break; }
    case 3: { cJSON *c = cJSON_AddObjectToObject(msg, "chat"); cJSON_AddNumberToObject(c, "id", 2.25); break; }
    default: {
        cJSON *c = cJSON_AddObjectToObject(msg, "chat");
        cJSON_AddStringToObject(c, "type", "private");
        double id = rid();
        cJSON_AddNumberToObject(c, "id", id);
        chat_ok = true;
        chat_id = (int64_t)id;
    }
    }
    if (rn(3) == 0) { cJSON *e = cJSON_AddArrayToObject(msg, "entities"); cJSON *x = cJSON_CreateObject(); cJSON_AddStringToObject(x, "type", "bold"); cJSON_AddItemToArray(e, x); }
    switch (rn(5)) {
    case 0: break;
    case 1: cJSON_AddNumberToObject(msg, "text", 4); break;
    default: {
        std::string t = rstr();
        cJSON_AddStringToObject(msg, "text", t.c_str());
        if (chat_ok) { want->has_text = true; want->chat_id = chat_id; *want_text = t; }
    }
    }
    return u;
}

static void updates_random() {
    for (int t = 0; t < 3000; t++) {
        cJSON *root = cJSON_CreateObject();
        cJSON_AddItemToObject(root, "ok", cJSON_CreateTrue());
        cJSON *res = cJSON_AddArrayToObject(root, "result");
        int n = (int)rn(6);
        tg_update_t want[8];
        std::string want_text[8];
        for (int i = 0; i < n; i++) cJSON_AddItemToArray(res, gen_update(&want[i], &want_text[i]));
        char *s = rn(2) ? cJSON_Print(root) : cJSON_PrintUnformatted(root);   // 整形あり（空白・改行・タブ）となし
        std::string body = s;
        cJSON_free(s);
        cJSON_Delete(root);
        js_iter it;
        CHECK(begin(body, &it) == TG_LIST, "begin %.200s", body.c_str());
        tg_update_t u;
        for (int i = 0; i < n; i++) {
            bool got = tg_updates_next(&it, &u);
            CHECK(got, "next %d/%d", i, n);
            if (!got) break;
            CHECK(u.has_id == want[i].has_id && (!u.has_id || u.update_id == want[i].update_id), "update_id %d: %.300s", i, body.c_str());
            CHECK(u.has_text == want[i].has_text && (!u.has_text || (u.chat_id == want[i].chat_id && text_of(u.text) == want_text[i])),
                  "text %d: %.300s", i, body.c_str());
        }
        CHECK(!tg_updates_next(&it, &u), "past end %d", n);
    }
}

static void updates_hand() {
    js_iter it;
    for (const char *b : {"", "{", "{\"ok\":true,}", "{\"ok\":true} x", "nul"}) CHECK(begin(b, &it) == TG_BAD, "bad %s", b);
    for (const char *b : {"{\"ok\":false,\"error_code\":409,\"description\":\"Conflict\"}", "{\"ok\":\"true\"}", "[1]", "{\"result\":[]}", "true"})
        CHECK(begin(b, &it) == TG_NOT_OK, "not ok %s", b);
    for (const char *b : {"{\"ok\":true}", "{\"ok\":true,\"result\":{}}", "{\"ok\":true,\"result\":null}"}) CHECK(begin(b, &it) == TG_EMPTY, "empty %s", b);
    tg_update_t u;
    CHECK(begin("{\"ok\":true,\"result\":[]}", &it) == TG_LIST && !tg_updates_next(&it, &u), "empty list");
    // Telegram は日本語や絵文字を \u でエスケープして返す。id は 2^53 を超えても int64 のまま読む
    std::string real = R"({"ok":true,"result":[{"update_id":9007199254740993,
 "message":{"message_id":42,"from":{"id":111,"is_bot":false,"first_name":"太郎","language_code":"ja"},
 "chat":{"id":-1001234567890123,"first_name":"太郎","type":"private"},"date":1733300000,
 "text":"こんにちは 😀 \"q\" \\ \/ \n"}}]})";
    CHECK(begin(real, &it) == TG_LIST && tg_updates_next(&it, &u), "real");
    CHECK(u.has_id && u.update_id == 9007199254740993LL, "real id");
    CHECK(u.has_text && u.chat_id == -1001234567890123LL && text_of(u.text) == "こんにちは 😀 \"q\" \\ / \n", "real text %s", text_of(u.text).c_str());
    CHECK(!tg_updates_next(&it, &u), "real end");
}

static void send_body() {
    static char buf[4096];
    for (int t = 0; t < 5000; t++) {
        int64_t id = (int64_t)rid();
        std::string text = rstr();
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "chat_id", (double)id);
        cJSON_AddStringToObject(o, "text", text.c_str());
        char *want = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
        size_t n = strlen(want);
        CHECK(tg_send_body(nullptr, 0, id, text.c_str()) == (int32_t)n, "count %s", want);
        memset(buf, 0x5A, sizeof buf);
        CHECK(tg_send_body(buf, n + 1, id, text.c_str()) == (int32_t)n && strcmp(buf, want) == 0, "body\n got %s\nwant %s", buf, want);
        memset(buf, 0x5A, sizeof buf);   // NUL の分が足りない: 失敗して、置き場の外に書かない
        CHECK(tg_send_body(buf, n, id, text.c_str()) == -1 && (uint8_t)buf[n] == 0x5A, "short %s", want);
        cJSON_free(want);
    }
    CHECK(tg_send_body(buf, sizeof buf, -1001234567890123LL, "a") > 0 && strcmp(buf, "{\"chat_id\":-1001234567890123,\"text\":\"a\"}") == 0, "big id %s", buf);
}

int main() {
    updates_hand();
    updates_random();
    send_body();
    printf("tg: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail != 0;
}
