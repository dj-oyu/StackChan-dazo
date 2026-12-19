// Muse の API（HTTPS）の本文の読み書き。通信はしない
#pragma once
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { MUSE_ACCESS_MAX = 1024, MUSE_REFRESH_MAX = 2048, MUSE_VM_TOKEN_MAX = 4096, MUSE_VM_ID_MAX = 127 };

typedef struct {
    char id[MUSE_VM_ID_MAX + 1];
    char token[MUSE_VM_TOKEN_MAX + 1];   // その VM につなぐときの鍵
} muse_vm_t;

// GET /fetch_vms の返事から、つなぐ VM を選ぶ: ペアリングのときに見ていたもの（preferred）、なければ default、なければ最初。
// URL と鍵の両方があるものだけを数え、その数を返す。返事が読めなければ -1。選んだ VM に使える ID がなければ out->id は空
int muse_pick_vm(const char *body, size_t n, const char *preferred, muse_vm_t *out);

// POST /device_token/refresh の Authorization と本文。収まらなければ false
bool muse_refresh_auth(char *out, size_t cap, const char *refresh);
bool muse_refresh_body(char *out, size_t cap, const char *node_id, const char *sdk_token);
bool muse_wake_body(char *out, size_t cap, const char *vm_id);   // POST /vm/wake
typedef struct { char access[MUSE_ACCESS_MAX + 1], refresh[MUSE_REFRESH_MAX + 1]; } muse_pair_t;
bool muse_read_pair(const char *body, size_t n, muse_pair_t *out);   // refresh の返事。2 つそろっていて、どちらも置き場に収まるときだけ true

#ifdef __cplusplus
}
#endif
