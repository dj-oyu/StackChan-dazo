// zclaw の通信を使う口。状態は持たず、決めるのは呼ぶ側（main/brain）
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "jscan.h"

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

// ---------- エージェント（zclaw の agent.c のループ。docs/zclaw-boundary.md の 2 章）。まだどこからも呼ばない（段 3）----------
// 頼みごとの出どころ。zclaw の message_source_t と同じ値（messages.h は外に見せないので、ここに写す）。
// 会話（履歴）は 2 つ: Telegram と、本体（ほかの全部）
typedef enum { ZC_FROM_USB, ZC_FROM_TELEGRAM, ZC_FROM_CRON, ZC_FROM_VOICE, ZC_FROM_KEYBOARD } zc_source_t;

typedef enum { ZC_TURN_START, ZC_THINKING, ZC_SEARCHING, ZC_TOOL, ZC_WAITING, ZC_REPLY, ZC_TURN_END } zc_kind_t;
typedef struct {
    zc_kind_t kind;
    uint32_t turn;        // zclaw_submit が返した番号
    zc_source_t source;
    // THINKING は道具の前の地の文、SEARCHING は調べる言葉か URL、TOOL は道具の名前。どれも返事の本文の中の JSON の文字列（js_str で読む）。
    // REPLY だけは、エスケープを直した文そのもの（p から n バイト。NUL で終わる）。どれも、呼び出しの間だけ読める
    js_val text;
    js_val args;          // TOOL の引数（JSON のオブジェクト）
    int seconds;          // WAITING: 送り直すまで待つ秒数
    bool ok;              // TURN_END: 返事かコマンドの答えを出して終わった
    // TURN_END で ok が偽のとき。履歴は、このターンの前に戻してある:
    //   cancelled / paused（/stop のあと）/ duplicate（20 秒以内の同じ文）/ rate_limited / no_key / unreachable /
    //   truncated / bad_response / refused / rejected / too_long（会話が置き場に入らない）/ max_rounds
    const char *reason;
    int status;           // TURN_END: 最後の HTTP の番号（送っていなければ 0、返事がなければ負）
} zc_event_t;
typedef enum { ZC_ALLOW, ZC_BUSY } zc_verdict_t;
// 出来事は、エージェントのタスクから呼ばれる（主のタスクではない）。答えを使うのは ZC_TOOL だけ: ZC_BUSY なら、その道具を動かさない。
// 受け取った 1 通ごとに、ZC_TURN_END が必ず 1 回来る。Claude に送るターンは TURN_START で始まり、
// コマンド（/stop など）は REPLY と TURN_END だけ、捨てたものは TURN_END だけ
typedef struct { zc_verdict_t (*on_event)(const zc_event_t *e, void *ctx); void *ctx; } zc_hooks_t;

// 置き場（PSRAM。会話 256 KB を 2 つ・返事 128 KB・返事の文 16 KB）を 1 回だけ取り、エージェントのタスクを始める。zclaw_init のあとに呼ぶ。
// Telegram を受け始めるのは zclaw_listen のまま。定期実行（cron）は、まだ始めない（段 6）
bool zclaw_start(const zc_hooks_t *hooks);
// 1 通を渡す。返すのはターンの番号（1 から）。渡せなければ 0。待たない。呼ぶのは 1 つのタスクから
uint32_t zclaw_submit(zc_source_t source, const char *text);
// ターンをやめさせる。通信の途中は止められず、返事が戻ってから止まる。覚えるのは、最後に言われた番号 1 つ
void zclaw_cancel(uint32_t turn);

#ifdef __cplusplus
}
#endif
