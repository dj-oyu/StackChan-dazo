// Muse のアバターの動画（待機中・作業中など。MP4）を、つながっているセッションで VM から読む。
// GET /api/gadget/identity で URL を知り、そのファイルを少しずつ file に集める。どの関数も muse_control と同じタスクから呼ぶ
#pragma once
#include "muse_control.h"
#ifdef __cplusplus
extern "C" {
#endif

enum { MUSE_CLIP_MAX = 2 * 1024 * 1024, MUSE_CLIP_PIECE = 32 * 1024, MUSE_CLIP_NAMES = 256 };

typedef enum { MUSE_CLIP_WAIT, MUSE_CLIP_IDENTITY, MUSE_CLIP_FILE, MUSE_CLIP_READY, MUSE_CLIP_FAILED } muse_clip_stage_t;

typedef struct {
    char kind[32];        // "idle" など。空なら、names に一覧を書くだけ
    bool light;           // 明るい背景のものを先に探す（なければ、もう一方）
    uint8_t *file;        // MUSE_CLIP_MAX バイト。16 の倍数の番地から
    size_t len;
    muse_clip_stage_t stage;
    const char *why;      // FAILED の理由（短い英語）
    int status;           // 最後の HTTP の状態
    char names[MUSE_CLIP_NAMES];   // VM にある動画の名前（JSON の配列）
    char url[512], etag[96];
} muse_clip_t;

// kind・light・file を入れ、ほかを 0 にして呼び始める。READY か FAILED になったら true
bool muse_clip_step(muse_clip_t *c, muse_control_t *m, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
