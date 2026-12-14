// 読み上げの前処理: 文を、読み上げの辞書（sanoTTS-jp の jdict）で引ける形にする。
// 順番は 1. 英単語をカタカナの読みに置き換える（en_kana） 2. 残りの半角の英数字・記号・カナを全角に直す（Open JTalk の text2mecab）。
// 逆にはできない: 先に全角にすると、英単語が英単語の辞書（半角で引く）に当たらず、全部 1 字ずつ読まれる。
// 1 文字の語・全部大文字の語（PC）・英単語の辞書にない語は、全角になって読み上げの辞書が読む
#pragma once
#include <stddef.h>

#include "en_kana.h"

#ifdef __cplusplus
extern "C" {
#endif

// in を前処理して out に書く（NUL で終わる）。tmp は途中の置き場。e が NULL（英単語の辞書の区画が空）なら全角に直すだけ。
// 0 で成功、tmp か out に入りきらなければ負
int tts_text_prep(const en_kana_t *e, const char *in, char *tmp, size_t tmp_n, char *out, size_t out_n);

#ifdef __cplusplus
}
#endif
