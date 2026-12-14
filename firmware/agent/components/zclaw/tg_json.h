// Telegram の JSON（getUpdates の返事を読む・sendMessage の本文を書く）。jscan で読み書きし、確保をしない。
// zclaw の telegram.c（patches/zclaw.patch）から呼ぶ。ESP-IDF に依存しない（PC のテスト test/host/tg_test.cpp）
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "jscan.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TG_BAD,      // JSON として読めない
    TG_NOT_OK,   // "ok" が true でない
    TG_EMPTY,    // "result" が配列でない（届いたものはない）
    TG_LIST,     // "result" の配列を回せる
} tg_updates_t;

// getUpdates の返事 buf[0..len) を確かめる。buf は jscan の 4.7 の置き場の中に置く。TG_LIST なら *it で result を回す
tg_updates_t tg_updates_begin(const char *buf, size_t len, js_iter *it);

typedef struct {
    bool has_id;         // update_id が整数（int64 のまま読む。double を通さない）
    int64_t update_id;
    bool has_text;       // message.text が文字列で、message.chat.id が整数
    int64_t chat_id;
    js_val text;         // 中身は js_str で写す（エスケープを直し、字の境目で切る）
} tg_update_t;
bool tg_updates_next(js_iter *it, tg_update_t *u);   // 次の 1 件。なければ false

// sendMessage の本文 {"chat_id":…,"text":"…"}。NUL を足して長さを返す。buf が NULL なら長さだけ。足りなければ -1
int32_t tg_send_body(char *buf, size_t cap, int64_t chat_id, const char *text);

#ifdef __cplusplus
}
#endif
