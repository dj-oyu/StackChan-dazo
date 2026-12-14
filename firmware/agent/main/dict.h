// かな漢字変換の辞書を引く。ESP-IDF に依存しないので、PC で試せる（test/host/dict_test.cpp）。
// 辞書は skk_core の形で、Flash をそのまま読む。動的メモリは使わない
#pragma once
#include <stddef.h>
#include <stdint.h>

struct DictWord {
    const char *text;   // sel 番目の候補。終わりの 0 はない。sel >= n なら nullptr
    int bytes, n;       // n は候補の数
};

// base は 8 バイトに揃える。壊れている・別の形・まだ書いていない辞書なら false（そのあと dict_find は候補なし）
bool dict_open(const uint8_t *base, size_t len);
// pre の先頭から stem バイトが引く読みで、うしろは送りがな（なければ stem == 全体の長さ）。
// drawable が false を返す候補（画面の字にないもの）は飛ばす
DictWord dict_find(const char *pre, int stem, int sel, bool (*drawable)(const char *s, int bytes));
