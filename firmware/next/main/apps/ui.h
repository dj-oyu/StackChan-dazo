// 本体の画面（§15.1 apps/）。状態 w を見て、今の画面を描く。
// 初期設定の画面（Telegram の準備の手順）、設定画面、キーボードと、ほかの画面の見出し
#pragma once
#include "apps/text.h"
#include "sc_core.h"

// 状態が変わるたびに呼ぶ。出すページが変わったら "ui: guide=<ページ|none>" をログに出す（QEMU のテストが見る）
// 画面を描き直すときは true を返す。そのときは、画面の全部の帯を ui_band で描く
bool ui_show(const sc_world_t *w);
void ui_band(const Band &b);
void ui_home(const Band &b);    // ホームで、顔の上に重ねて描く（ログのマークと、出ていれば入力欄か吹き出し）
int ui_set_reply(const char *text);   // 吹き出しに出す返事を写し、ページ数を返す（出すものがなければ 0）
// ログ画面（logview.cpp）。logview_load で見える行を写してから、帯ごとに描く
void logview_load(const sc_world_t *w);
bool logview_stale();   // 新しい行が来て、写し直すとよいか（さかのぼっている間は false）
bool logview_more();    // もっと古い行があるか
void logview_band(const Band &b);
// 見張りの間に QR コードで出す、本体のページの URL（Wi-Fi で IP が取れたら main が渡す。空なら出さない）
void ui_set_url(const char *url);
// 設定画面に出す、項目ごとの様子
enum ItemState { ITEM_EMPTY, ITEM_SET, ITEM_SAVED, ITEM_FAILED };
void ui_set_item(int item, ItemState state);
// 打った秘密の最後の 1 字を隠す時刻になったら、1 回だけ true（描き直す）
bool ui_tick();
