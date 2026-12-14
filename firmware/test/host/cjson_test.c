// にせの cJSON（agent/components/zclaw/cJSON.h・zc_cjson.c）のテスト。このファイルを 2 回ビルドする: 本物の cJSON（test/cjson）と、にせもの。
// 同じ種のでたらめな入力と端の入力に同じ操作をして、結果を 1 行ずつ書き出す。run.sh が 2 つの出力をバイトまで比べる。
// 使うのは、にせものが持つ関数だけ。にせものだけの決まり（置き場が足りないとき・根の数・本物とわざと変えたところ）は、
// にせもののビルド（ZC_CJSON_ARENA がある）のときだけ、最後に確かめる
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "cJSON.h"

static uint64_t s_rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17; return (uint32_t)(s_rng >> 32); }
static uint32_t rn(uint32_t n) { return rnd() % n; }
#define PICK(a) ((a)[rn(sizeof(a) / sizeof((a)[0]))])

// 本文は、揃った置き場に置く（jscan の 4.7）。後ろは紛らわしい字で埋め、長さだけで読むことを確かめる
static _Alignas(16) char s_doc[1 << 17];
static size_t s_len;
static void put(const char *s) { size_t n = strlen(s); memcpy(s_doc + s_len, s, n); s_len += n; }
static void put_ws(void) { if (rn(6) == 0) put(PICK(((const char *[]){" ", "\n", "\t", "\r\n  "}))); }

static const char *const KEYS[] = {"key", "Key", "KEY", "type", "TYPE", "a", "A", "", "キー", "value", "id", "nested", "Nested",
                                   "ke\\u0079", "\\u0041", "t\\u0079pe", "x\\ny"};
static const char *const ASK[] = {"key", "KEY", "type", "a", "", "キー", "value", "ID", "nested", "x\ny", "added", "none"};
static const char *const NUMS[] = {"0", "-0", "-0.0", "1", "-1", "7", "23", "59", "1440", "1441", "2147483647", "2147483648", "-2147483648",
    "-2147483649", "2147483646.9", "-2147483648.5", "12345678901234567890", "-98765432109876543210987654321098765432", "1.5", "-1.5", "0.1",
    "0.30000000000000004", "3.999", "-3.999", "1e3", "1E3", "1e+2", "25e-1", "1.0", "1e400", "-1e400", "4.9e-324", "1.7976931348623157e308",
    "123456789.123456789", "1e-7", "100000000000000000000", "0.000001"};

static void gen_string(void) {
    put("\"");
    for (int n = (int)rn(12); n > 0; n--) {
        char c[2] = {(char)(0x20 + rn(0x5f)), 0};
        switch (rn(10)) {
        case 0: put(PICK(((const char *[]){"\\\"", "\\\\", "\\/", "\\b", "\\f", "\\n", "\\r", "\\t"}))); break;
        case 1: put(PICK(((const char *[]){"\\u0041", "\\u00e9", "\\u3042", "\\u001f", "\\uFFFF", "\\ud83d\\ude00", "\\uD83D\\uDE00", "\\u007f"}))); break;
        case 2: put(PICK(((const char *[]){"あ", "é", "😀", "漢", "\x7f", "\xff", "\x80"}))); break;
        default: if (c[0] != '"' && c[0] != '\\') put(c);
        }
    }
    put("\"");
}

static void gen_value(int depth) {
    uint32_t r = rn(depth > 5 ? 6 : 9);
    put_ws();
    if (r == 0) gen_string();
    else if (r <= 2) put(PICK(NUMS));
    else if (r == 3) { char s[24]; snprintf(s, sizeof s, "%d", (int)rnd() >> rn(32)); put(s); }
    else if (r == 4) { char s[40]; snprintf(s, sizeof s, "%d.%u", (int)rnd() >> rn(32), rn(100000)); put(s); }
    else if (r == 5) put(PICK(((const char *[]){"true", "false", "null"})));
    else {
        bool obj = r != 6;
        put(obj ? "{" : "[");
        for (int i = 0, n = (int)rn(6); i < n; i++) {
            if (i) put(",");
            if (obj) { put_ws(); put("\""); put(PICK(KEYS)); put("\""); put_ws(); put(":"); }
            gen_value(depth + 1);
        }
        put_ws();
        put(obj ? "}" : "]");
    }
    put_ws();
}

static void show(const char *what, const cJSON *c) {
    if (!c) { printf("%s: none\n", what); return; }
    printf("%s: t=%d str=%d num=%d i=%d d=%.17g v=", what, c->type & 0xFF, cJSON_IsString(c), cJSON_IsNumber(c), c->valueint, c->valuedouble);
    for (const char *p = c->valuestring; p && *p; p++) printf("%02x", (unsigned char)*p);
    printf("%s\n", c->valuestring ? "." : "(null)");
}

static void show_print(const cJSON *c) {
    char *s = cJSON_PrintUnformatted(c);
    printf("print: %s\n", s ? s : "(null)");
    cJSON_free(s);
}

// 名前を一通り引く。引けた節の中も引く（オブジェクトでない節から引くと「ない」になることも見る）
static void ask(const cJSON *o, int depth) {
    for (size_t i = 0; i < sizeof ASK / sizeof ASK[0]; i++) {
        const cJSON *c = cJSON_GetObjectItem(o, ASK[i]);
        if (c || depth == 0) show(ASK[i], c);
        if (c && depth < 3) ask(c, depth + 1);
    }
}

static void parsed(size_t len) {
    memset(s_doc + len, '"', 64);
    cJSON *root = cJSON_ParseWithLength(s_doc, len);
    printf("parse %u: %s\n", (unsigned)len, root ? "ok" : "none");
    if (!root) return;
    show("root", root);
    int order = (int)rn(3);   // 書き出す前に引く・書き出してから引く（子を作り終えた節から引く）・子を足してから
    if (order == 1) show_print(root);
    if (order == 2) printf("add: %d\n", cJSON_AddNumberToObject(root, "added", 7) != NULL);
    ask(root, 0);
    show_print(root);
    ask(root, 0);
    cJSON_Delete(root);
}

static void fill(cJSON *o) {
    static const double D[] = {0, -0.0, 1, 255, 1440, 2147483647.0, 2147483648.0, -2147483648.0, -2147483649.0, 2147483646.9, 0.1, -1.5,
                               1e300, -1e300, 1e-7, 123456789.123456789, 9007199254740993.0, HUGE_VAL, -HUGE_VAL};
    for (int n = (int)rn(7); n > 0; n--) {
        const char *k = PICK(ASK);
        uint32_t r = rn(5);
        char s[40];
        size_t len = rn(sizeof s);
        for (size_t i = 0; i < len; i++) s[i] = (char)(rn(4) ? 0x20 + rn(0x60) : 1 + rn(255));
        s[len] = 0;
        if (r == 0) printf("addstr: %d\n", cJSON_AddStringToObject(o, k, s) != NULL);
        else if (r == 1) printf("addbool: %d\n", cJSON_AddBoolToObject(o, k, (int)rn(3)) != NULL);
        else if (r == 2) printf("addnum: %d\n", cJSON_AddNumberToObject(o, k, PICK(D)) != NULL);
        else if (r == 3) printf("addnum: %d\n", cJSON_AddNumberToObject(o, k, (double)((int)rnd() >> rn(32))) != NULL);
        else printf("addnum: %d\n", cJSON_AddNumberToObject(o, k, (double)(int)rnd() / (double)(1 + rn(1000))) != NULL);
    }
}

static void built(void) {
    cJSON *arr = cJSON_CreateArray(), *lone = cJSON_CreateObject();
    for (int n = (int)rn(5); n > 0; n--) {
        cJSON *o = rn(6) ? cJSON_CreateObject() : cJSON_CreateArray();
        fill(o);
        if (rn(4) == 0) {   // 名前のない子を持つオブジェクト（本物は "" という名前で書く）と、入れ子の配列
            cJSON *in = cJSON_CreateObject();
            fill(in);
            printf("nest: %d\n", cJSON_AddItemToArray(o, in));
        }
        ask(o, 0);
        printf("item: %d\n", cJSON_AddItemToArray(arr, o));
        ask(o, 0);
    }
    fill(lone);
    ask(lone, 0);
    show_print(lone);
    show_print(arr);
    ask(arr, 0);
    cJSON_Delete(lone);
    cJSON_Delete(arr);
}

static void edges(void) {
    static const char *const BAD[] = {"", " ", "{", "}", "[", "[1,", "[1,]", "{\"a\":}", "{\"a\" 1}", "{\"a\":1,}", "[1 2]", "nul", "tru", "\"abc",
                                      "\"a\\x\"", "\"\\u12\"", "{a:1}", "'a'", "[\"a\":1]", "{1:2}", "-"};
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) { s_len = 0; put(BAD[i]); parsed(s_len); }
    cJSON *o = cJSON_CreateObject(), *a = cJSON_CreateArray(), *o2 = cJSON_CreateObject();
    show("null object", cJSON_GetObjectItem(NULL, "a"));
    show("null name", cJSON_GetObjectItem(o, NULL));
    printf("is: %d %d\n", cJSON_IsString(NULL), cJSON_IsNumber(NULL));
    printf("add null: %d %d %d %d %d\n", cJSON_AddStringToObject(o, "k", NULL) != NULL, cJSON_AddStringToObject(NULL, "k", "v") != NULL,
           cJSON_AddStringToObject(o, NULL, "v") != NULL, cJSON_AddNumberToObject(NULL, "k", 1) != NULL, cJSON_AddBoolToObject(o, NULL, 1) != NULL);
    printf("item null: %d %d %d\n", cJSON_AddItemToArray(NULL, o2), cJSON_AddItemToArray(a, NULL), cJSON_AddItemToArray(a, a));
    printf("parse null: %d\n", cJSON_ParseWithLength(NULL, 0) != NULL);
    show_print(NULL);
    show_print(o);
    show_print(a);
    cJSON_Delete(NULL);
    cJSON_Delete(o);
    cJSON_Delete(a);
    cJSON_Delete(o2);
}

#ifdef ZC_CJSON_ARENA
static int s_fail;
#define CHECK(c) do { if (!(c)) { s_fail++; fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); } } while (0)
static cJSON *doc(const char *s) { s_len = 0; put(s); memset(s_doc + s_len, '"', 64); return cJSON_ParseWithLength(s_doc, s_len); }

static void fake_only(void) {
    enum { NODE = (sizeof(cJSON) + 7) & ~7u, FULL = ZC_CJSON_ARENA / NODE };
    static cJSON *all[FULL + 1];
    // 置き場が空のとき、最初の節は置き場の頭に来る。「空に戻った」は、次の節がまた頭に来ることで見る
    cJSON *base = cJSON_CreateObject();
    cJSON_Delete(base);
    for (int round = 0; round < 2; round++) {   // 使い切る → 全部 NULL → 最後の根を消すまで戻らない → 戻る、を 2 回
        int n = 0;
        while (n <= FULL && (all[n] = cJSON_CreateObject())) n++;
        CHECK(n == FULL && all[0] == base);
        CHECK(!cJSON_CreateArray() && !doc("{}") && !cJSON_AddNumberToObject(all[0], "a", 1));
        for (int i = 1; i < n; i++) cJSON_Delete(all[i]);
        CHECK(!cJSON_CreateObject());
        cJSON_Delete(all[0]);
    }
    cJSON *a = cJSON_CreateArray(), *o = cJSON_CreateObject(), *o2 = cJSON_CreateObject();
    CHECK(a == base && cJSON_AddItemToArray(a, o));
    cJSON_Delete(o);    // 付けた節は根でない。消しても数は変わらない
    cJSON_Delete(o2);
    cJSON_Delete(o2);   // 2 回消しても数は変わらない
    cJSON *x = cJSON_CreateObject();
    CHECK(x != base);   // a が生きているので、戻っていない
    cJSON_Delete(a);
    cJSON *y = cJSON_CreateObject();
    CHECK(y != base);   // x が生きている
    cJSON_Delete(x);
    cJSON_Delete(y);    // これで根がなくなる
    // 途中で足りなくなる: 大きすぎる文字列は付かないが、それまでの木は書き出せる。書き出す場所がなければ NULL
    static char big[ZC_CJSON_ARENA];
    memset(big, 'x', sizeof big - 1);
    o = cJSON_CreateObject();
    CHECK(o == base && cJSON_AddNumberToObject(o, "n", 1) && !cJSON_AddStringToObject(o, "s", big));
    char *out = cJSON_PrintUnformatted(o);
    CHECK(out && strcmp(out, "{\"n\":1}") == 0);
    big[ZC_CJSON_ARENA / 2] = 0;
    CHECK(cJSON_AddStringToObject(o, "s", big) && !cJSON_PrintUnformatted(o));
    cJSON_Delete(o);
    // 読むときは範囲だけ覚えるので、大きな本文でも根は作れる。置き場に入らない値は引けない（NULL）。小さい値は引ける
    s_len = 0;
    put("{\"big\":\"");
    memset(s_doc + s_len, 'y', ZC_CJSON_ARENA);
    s_len += ZC_CJSON_ARENA;
    put("\",\"small\":5}");
    o = cJSON_ParseWithLength(s_doc, s_len);
    CHECK(o == base && !cJSON_GetObjectItem(o, "big") && cJSON_GetObjectItem(o, "SMALL")->valueint == 5 && !cJSON_PrintUnformatted(o));
    CHECK(cJSON_GetObjectItem(o, "small") != cJSON_GetObjectItem(o, "small"));   // 引くたびに新しい節
    cJSON_Delete(o);
    // 本物とわざと変えたところ（cJSON.h の頭）
    o = doc("{\"a\":\"\\ud800\",\"b\":\"x\\u0000y\"}");
    CHECK(o == base && strcmp(cJSON_GetObjectItem(o, "a")->valuestring, "\xEF\xBF\xBD") == 0);
    CHECK(strcmp(cJSON_GetObjectItem(o, "b")->valuestring, "x\xEF\xBF\xBDy") == 0);
    cJSON_Delete(o);
    CHECK(!doc("01") && !doc("{\"a\":1}}") && !doc("1 x") && !doc("\"a\x01\"") && !doc("1."));
    s_len = 0;
    for (int i = 0; i < 33; i++) put("[");
    for (int i = 0; i < 33; i++) put("]");
    CHECK(!cJSON_ParseWithLength(s_doc, s_len) && cJSON_ParseWithLength(s_doc + 1, s_len - 2) == base);   // 深さは 32 まで
    cJSON_Delete(base);
    CHECK(cJSON_CreateObject() == base);
    cJSON_Delete(base);
    fprintf(stderr, "cjson fake only: %s\n", s_fail ? "FAIL" : "ok");
}
#endif

int main(void) {
    edges();
    for (int i = 0; i < 4000; i++) {
        s_len = 0;
        gen_value(0);
        size_t len = s_len;
        parsed(len);
        // 途中で切れた本文は、どちらも断る（根が配列・オブジェクト・文字列のときだけ。数は、切れても数のことがある）
        size_t at = 0;
        while (at < len && strchr(" \n\t\r", s_doc[at])) at++;
        if (at < len && strchr("{[\"", s_doc[at])) {
            size_t end = len;
            while (strchr(" \n\t\r", s_doc[end - 1])) end--;
            parsed(rn((uint32_t)end));
        }
    }
    for (int i = 0; i < 2000; i++) built();
#ifdef ZC_CJSON_ARENA
    fake_only();
    return s_fail != 0;
#else
    return 0;
#endif
}
