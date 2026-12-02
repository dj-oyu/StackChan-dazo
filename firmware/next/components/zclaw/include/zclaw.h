// zclaw の通信を使う口。状態は持たず、決めるのは呼ぶ側（main/brain）
#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZCLAW_TEXT_MAX 1536   // 受け取る 1 通のバイト数（終わりの 0 を含む）

typedef enum {
    ZCLAW_DONE,        // 返事が来た（status に HTTP の番号）
    ZCLAW_NO_REPLY,    // つながらない・途中で切れた
    ZCLAW_NO_KEY,      // API キーが入っていない
    ZCLAW_LIMIT,       // 本体の回数制限（1 時間・1 日）
    ZCLAW_TOO_LARGE,   // 返事が buf に入らない
} zclaw_result_t;

void zclaw_init(void);                  // NVS から設定を読む。通信はしない
const char *zclaw_model(void);
// Claude に送り、返事を buf に入れる。終わるまで戻らない
zclaw_result_t zclaw_ask(const char *request, char *buf, size_t n, int *status);

// Telegram を受け始める（1 回だけ。ネットにつながってから）。たまっていた古いメッセージは捨てる
bool zclaw_listen(void);
bool zclaw_receive(char *text);         // 登録した相手からの 1 通（ZCLAW_TEXT_MAX バイト）。なければすぐ false
bool zclaw_send(const char *text);      // 登録した相手に送る（4095 バイトまで）。終わるまで戻らない

#ifdef __cplusplus
}
#endif
