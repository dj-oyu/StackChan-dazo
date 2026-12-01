// 本体の画面（§15.1 apps/）。状態 w を見て、今の画面を描く。
// いまは初期設定の画面（Telegram の準備の手順）と、ほかの画面の見出しだけ
#pragma once
#include "apps/text.h"
#include "sc_core.h"

// 状態が変わるたびに呼ぶ。出すページが変わったら "ui: guide=<ページ|none>" をログに出す（QEMU のテストが見る）
// 画面を描き直すときは true を返す。そのときは、画面の全部の帯を ui_band で描く
bool ui_show(const sc_world_t *w);
void ui_band(const Band &b);
// 見張りの間に QR コードで出す、本体のページの URL（Wi-Fi で IP が取れたら main が渡す。空なら出さない）
void ui_set_url(const char *url);
