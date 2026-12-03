// 読み上げの前処理。順番と理由は include/tts_text.h
#include "tts_text.h"

#include "text2mecab.h"

int tts_text_prep(const en_kana_t *e, const char *in, char *tmp, size_t tmp_n, char *out, size_t out_n)
{
    if (e && en_kana_convert(e, in, tmp, tmp_n) < 0) return -1;                    // 1. 英単語を読みに（半角のうちに）
    return text2mecab(out, out_n, e ? tmp : in) == TEXT2MECAB_RESULT_SUCCESS ? 0 : -1;  // 2. 残りを全角に
}
