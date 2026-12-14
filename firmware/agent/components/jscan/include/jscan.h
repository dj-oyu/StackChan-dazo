// jscan: 確保をしない JSON の読み書き（docs/jscan-spec.md の 4 章が約束）
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define JS_MAX_DEPTH 32   // 入れ子の深さの上限。超えた文書は js_parse が断る
#define JS_MAX_KEYS 16    // js_keys に入れられるキーの数
#define JS_KEYS_BYTES 64  // js_keys のキーの長さの合計の上限

// ---- 読む ----

typedef enum { JS_NONE, JS_NULL, JS_FALSE, JS_TRUE, JS_NUM, JS_STR, JS_ARR, JS_OBJ } js_type_t;

// 本文の中の 1 つの値。p は値の最初の文字、n はその長さ。p == NULL は「ない」
typedef struct { const char *p; uint32_t n; } js_val;

// buf[0..len) 全体を JSON として確かめ、根の値を返す。だめなら「ない」。
// buf は 4.7 の置き場の中にあること（16 バイトに切り下げた番地から、切り上げた番地までが読める）
js_val js_parse(const char *buf, size_t len);

js_type_t js_type(js_val v);
js_val js_get(js_val obj, const char *key);   // 大文字小文字を区別する。同じキーが 2 つあれば前のもの

typedef struct { uint64_t mask[128]; uint64_t start; uint8_t n; uint8_t end[JS_MAX_KEYS]; } js_keys;
bool js_keys_init(js_keys *k, const char *const *names, int n);   // 数か長さの上限を超えたら false。名前は ASCII だけ
int js_get_keys(js_val obj, const js_keys *k, js_val *out);       // out[i] に names[i] の値。見つかった数

typedef struct { const char *p, *end; bool obj; } js_iter;
js_iter js_iter_begin(js_val v);
bool js_next(js_iter *it, js_val *key, js_val *val);   // key は NULL でもよい。配列なら *key は「ない」
int js_count(js_val v);
js_val js_at(js_val arr, int i);

bool js_is_true(js_val v);
bool js_int(js_val v, int64_t *out);   // 小数点も指数もなく、int64 に収まるときだけ

bool js_str_eq(js_val v, const char *s);
int32_t js_str(js_val v, char *dst, size_t cap);   // 中身の長さ。文字列でなければ -1。dst は文字の境目で切る
bool js_str_view(js_val v, const char **s, size_t *n);   // エスケープがなければ、写さずに中身を借りる

// ---- 書く ----

typedef struct {
    char *buf;
    size_t cap, len;   // buf == NULL なら、書かずに長さだけ数える
    uint32_t has;      // 深さごとに「もう要素がある」
    uint32_t obj;      // 深さごとに「オブジェクトの中」
    uint8_t depth;
    bool key;          // キーを書いて、値を待っている
    bool err;
} jw;

void jw_init(jw *w, char *buf, size_t cap);
void jw_obj(jw *w);
void jw_obj_end(jw *w);
void jw_arr(jw *w);
void jw_arr_end(jw *w);
void jw_key(jw *w, const char *k);
void jw_str(jw *w, const char *s);
void jw_strn(jw *w, const char *s, size_t n);
void jw_int(jw *w, int64_t v);
void jw_bool(jw *w, bool b);
void jw_raw(jw *w, const char *json, size_t n);   // memmove で写す（同じ置き場の、書く位置より後ろからでもよい）
int32_t jw_end(jw *w);   // 閉じきっていて失敗がなければ、NUL を足して長さ。そうでなければ -1

#ifdef __cplusplus
}
#endif
