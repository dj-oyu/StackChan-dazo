// 通信（Wi-Fi・ブラウザのページ・Telegram）。状態は持たず、起きたことを仕様のイベントにして post で渡す。
// 本体の設定（Wi-Fi・Telegram・Tailscale）は NVS の "sc" に入っている（next/provision.ps1 で書く）。
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "sc_core.h"

typedef void (*net_post_fn)(const sc_event_t *e);   // イベントを主のタスクに渡す（キューに積むだけ）

struct NetConfig {
    char wifi_ssid[33], wifi_pass[65];
    char tg_token[64], tg_chat[24];
    char ts_key[128];   // Tailscale の auth key。空なら Tailscale は使わない
};

// NVS から読む。Wi-Fi の名前があれば true（＝設定済み）
bool net_load_config(NetConfig *c);
// USB の口の 1 行「cfg <key> <value>」で NVS に書く（key は wifi_ssid / wifi_pass / tg_token / tg_chat / ts_key）。
// 値はログに出さない。書いたら再起動で効く
bool net_save_config(const char *key, const char *value);
const NetConfig *net_config();
const char *net_url();   // 本体のページの URL（http://<IP>/）。IP が取れる前は空   // net_start に渡した設定（Telegram が使う）
// Wi-Fi につなぎ続ける（切れたらつなぎ直す）。つながった・切れたを post する
void net_start(const NetConfig *c, net_post_fn post);
typedef void (*net_state_fn)(char *json, size_t n);  // ページに見せる様子（mode・still・alerts）を JSON で書く
// ブラウザのページ（映像・首・見張りの始め／終わり）を 80 番で、映像を 81 番で出す
void net_web_start(net_post_fn post, net_state_fn state);
// Tailscale: インターネットに出られるようになるたびに主のタスクから呼ぶ（初めは参加、2 回目からは口を開き直す）
void net_tailnet_start();
bool net_tailnet_up();   // いま tailnet につながっているか
// Telegram に写真つきで知らせる（別タスクで送る。失敗はログに出すだけ）
void net_tg_send_photo(const char *caption);
