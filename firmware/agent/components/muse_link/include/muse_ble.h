// Muse のペアリングの GATT サービス（NimBLE）。NimBLE のタスクで起きたことは順番に並べ、muse_ble_next で 1 つのタスクに渡す
// （mg_link_setup は、どの関数も同じタスクから呼ぶ決まり）
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef enum { MUSE_BLE_UP, MUSE_BLE_DOWN, MUSE_BLE_MTU, MUSE_BLE_WRITE } muse_ble_event_t;   // MTU の中身は uint16_t、WRITE は書かれたもの
enum { MUSE_BLE_WRITE_MAX = 512 };

bool muse_ble_start(const char *name, bool set_up);   // 広告を始める。切れたら、また広告を出す
// 次のできごと。data（MUSE_BLE_WRITE_MAX バイト）に中身を入れて長さを返す。wait_ms 待ってもなければ -1
int muse_ble_next(muse_ble_event_t *ev, uint8_t *data, int wait_ms);
int muse_ble_notify(const uint8_t *data, size_t n);   // MGLS_OK / MGLS_AGAIN（空きがない）/ 負（つながっていない）
void muse_ble_disconnect(void);
void muse_ble_status(const char *s, size_t n);        // TX を読まれたときに返すもの

#ifdef __cplusplus
}
#endif
