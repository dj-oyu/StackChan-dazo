#include "dict.h"
#include <string.h>
#include "skk_core.h"

static skk_dict_t s_dict;
static bool s_open;

bool dict_open(const uint8_t *base, size_t len) {
    // 領域は辞書より大きくてよい。壊れた辞書で変な字を出さないよう、中身の CRC まで確かめる
    s_open = skk_dict_open(&s_dict, {base, len}, SKK_OPEN_VERIFY) == SKK_OK;
    return s_open;
}

// 送りがなの最初のかなから、辞書の見出しの終わりの子音（うごk の k）を決める。決まらなければ nullptr。
// 音便（っ・ん・い）は元の行が 1 つに決まらず、音便そのものの見出しは辞書にほとんどない（SKK-JISYO.ML の「とt」は「撮」だけ）。
// だから、元になりうる行を、多い順に全部引く
static const char *consonants(const char *kana) {
    static const struct { const char *keys, *kana; } ROWS[] = {
        {"tru", "っ"}, {"mbn", "ん"}, {"ikg", "い"}, {"jz", "じ"},
        {"a", "あ"}, {"u", "う"}, {"e", "え"}, {"o", "お"}, {"k", "かきくけこ"}, {"g", "がぎぐげご"},
        {"s", "さしすせそ"}, {"z", "ざずぜぞ"}, {"t", "たちつてと"}, {"d", "だぢづでど"}, {"n", "なにぬねの"},
        {"h", "はひふへほ"}, {"b", "ばびぶべぼ"}, {"p", "ぱぴぷぺぽ"}, {"m", "まみむめも"}, {"y", "やゆよ"},
        {"r", "らりるれろ"}, {"w", "わを"},
    };
    for (const auto &r : ROWS)
        for (const char *p = r.kana; *p; p += 3)   // かなは、どれも 3 バイト
            if (strncmp(p, kana, 3) == 0) return r.keys;
    return nullptr;
}

DictWord dict_find(const char *pre, int stem, int sel, bool (*drawable)(const char *s, int bytes)) {
    DictWord out = {};
    char key[SKK_READING_MAX];
    if (!s_open || stem + 1 > (int)sizeof key) return out;
    memcpy(key, pre, stem);
    const bool ari = pre[stem] != 0;
    const char *keys = ari ? consonants(pre + stem) : "";
    if (!keys) return out;
    static skk_cand_t cand[3 * SKK_CAND_MAX];   // 大きいのでスタックに置かない（呼ぶのは main のタスクだけ）
    size_t found = 0;
    do {   // 送りがながなければ 1 回だけ
        if (ari) key[stem] = *keys++;
        size_t n = 0;
        if (skk_lookup(&s_dict, ari ? SKK_BLK_ARI : SKK_BLK_NASI, key, stem + ari, cand + found, SKK_CAND_MAX, &n) == SKK_OK) found += n;
    } while (*keys);
    for (size_t i = 0; i < found; i++) {
        size_t bytes = 0, other;
        const char *text = skk_cand_text(&s_dict, &cand[i], &bytes);
        bool skip = !text || !drawable(text, (int)bytes);
        for (size_t j = 0; j < i && !skip; j++) {   // ほかの行にもあった候補
            const char *t = skk_cand_text(&s_dict, &cand[j], &other);
            skip = t && other == bytes && memcmp(t, text, bytes) == 0;
        }
        if (skip) continue;
        if (out.n++ == sel) {
            out.text = text;
            out.bytes = (int)bytes;
        }
    }
    return out;
}
