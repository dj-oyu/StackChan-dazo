// Muse の VM とのセッションの、命令の側（POST /api/gadget/control）。名乗り（link.register）、頼まれたこと（link.invoke）、その返事（link.result）。
// 通信は Muse Gadget SDK の mg_link_session が行い、ここは mg_link_carrier の 2 つの列（届いたもの・送るもの）だけを見る。
// どの関数も mgl_run と同じタスクから呼ぶ。確保はしない
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "jscan.h"
#include "mg_link_carrier.h"
#include "mgc_wire.h"
#ifdef __cplusplus
extern "C" {
#endif

enum {
    MUSE_MSG_MAX = 16 * 1024 + 64,   // VM から届く 1 通
    MUSE_RECORD_MAX = 32 * 1024,     // VM からの 1 件の JSON。長いものは読み飛ばす
    MUSE_REPLY_MAX = 16 * 1024,      // こちらから送る 1 件の JSON
    MUSE_CHUNK_MAX = 8192,
    MUSE_ID_MAX = 128,
};

typedef struct {
    const char *name, *description;
    const char *required, *optional;   // 引数の説明（JSON のオブジェクト）
    // out に payload（JSON の値 1 つ）を書いて NULL を返す。できなければ理由（短い英語。Muse に返る）。すぐに終わること
    const char *(*run)(js_val params, jw *out);
} muse_cmd_t;

typedef struct {
    const char *node_id, *display_name, *version, *model_id, *model_name;
    const muse_cmd_t *cmds;
    int ncmds;
} muse_identity_t;

typedef enum { MUSE_LINK_DOWN, MUSE_LINK_OPEN, MUSE_LINK_REGISTERED, MUSE_LINK_REFUSED, MUSE_LINK_UNPAIRED } muse_link_t;

// VM のファイルや情報を読む GET。命令の口とは別の stream で、同時に 1 つ
typedef enum { MUSE_GET_IDLE, MUSE_GET_BUSY, MUSE_GET_DONE, MUSE_GET_FAILED } muse_get_state_t;
typedef struct {
    muse_get_state_t state;
    const char *why;      // FAILED の理由（短い英語）
    int status;           // HTTP の状態
    uint8_t *buf;
    size_t cap, len;
    size_t total;         // Content-Range にあるファイル全体の長さ。なければ 0
    char etag[96];        // なければ ""
    int64_t stream;
    uint32_t at;          // 最後に何か届いた時刻
} muse_get_t;

typedef struct {
    mglc_t *carrier;
    muse_get_t get;
    const muse_identity_t *id;
    void (*log)(const char *line);   // 命令の名前と長さだけ。中身も ID も来ない
    muse_link_t link;                // UNPAIRED は、次につながっても戻らない
    uint32_t invokes;                // 受けた命令の数
    uint32_t sid, seq, reg_at, beat_at;
    bool reg_waiting, beat;
    char reg_id[24];
    size_t in_n, skip, tx_n, tx_off;   // skip: 長すぎる 1 件の、まだ届いていない残り
    uint8_t msg[MUSE_MSG_MAX];
    char in[16 + MUSE_RECORD_MAX + 4 + MUSE_MSG_MAX + 16];   // 使うのは 16 バイトめから。前後に 16 バイトずつ空けて、jscan が読んでよい所に収める
    char tx[4 + MUSE_REPLY_MAX];
    uint8_t out[MUSE_CHUNK_MAX + MGC_WIRE_CHUNK_OVERHEAD];
} muse_control_t;

void muse_control_init(muse_control_t *m, mglc_t *carrier, const muse_identity_t *id, void (*log)(const char *line));
void muse_control_step(muse_control_t *m, uint32_t now_ms);   // 届いたものをさばき、送るものを列に積む。セッションの間、続けて呼ぶ
// path を読んで buf に入れ始める。want が 0 でなければ、offset から want バイトだけ（Range）。結果は m->get に入る。
// 登録がすんでいない、前のものが終わっていない、列に空きがないときは false（何も変わらない）
bool muse_control_get(muse_control_t *m, const char *path, size_t offset, size_t want, uint8_t *buf, size_t cap, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
