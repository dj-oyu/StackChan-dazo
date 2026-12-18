// 読み上げの字幕（voice/tts.cpp）。字幕は原文（漢字かな交じり）の文ごとに出す。ESP-IDF に依存しない（PC のテスト listen_test.cpp）。
// 前処理（英単語のカナ・全角）のあとでは原文の位置が分からないので、読み上げは原文を先に文で切り、文ごとに前処理する。
// 文を合成し始めるとき、その文の音が始まる位置（輪のサンプルの番号）を印として残し、聞こえている位置から出す文を選ぶ
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// s が区切り（。！？!? と改行。closing なら閉じかっこも）で始まれば、その長さ。でなければ 0
inline size_t caption_end_at(const char *s, size_t n, bool closing) {
    static const char *const kEnd[] = {"。", "！", "？", "」", "』", "）"};   // 後ろの 3 つは閉じかっこ
    if (n && (*s == '!' || *s == '?' || *s == '\n' || (closing && *s == ')'))) return 1;
    for (int i = 0; i < (closing ? 6 : 3); i++)
        if (n >= 3 && memcmp(s, kEnd[i], 3) == 0) return 3;
    return 0;
}

// 原文の先頭から、文の終わりまでの長さ。続く区切りと閉じかっこも同じ文に含める。区切りがなければ n
inline size_t caption_sentence(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (i && s[i] == '\f') return i;   // スライドのページの切れ目
        size_t e = caption_end_at(s + i, n - i, false);
        if (!e) continue;
        for (i += e; i < n && (e = caption_end_at(s + i, n - i, true)) > 0;) i += e;
        return i;
    }
    return n;
}

// スライドの話す文（components/draw）は、ページの頭に印「\f<資料の番号 1 字><ページ 1 字>」がある。ページは 'A' が 1 ページ目。
// 押されて飛ぶので、並び順に数えずに印に書く。*s が印なら飛ばして、資料の番号とページを返す
inline bool caption_break(const char **s, const char *end, int *deck, int *page) {
    if (end - *s < 3 || **s != '\f' || (*s)[2] < 'A' || (*s)[2] > 'Z') return false;
    *deck = (*s)[1], *page = (*s)[2] - 'A' + 1;
    *s += 3;
    return true;
}

// 前後の改行と空白（全角の空白も）を削る。n は削ったあとの長さになる
inline const char *caption_trim(const char *s, size_t *n) {
    auto ascii = [](char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t'; };
    auto wide = [](const char *p) { return memcmp(p, "　", 3) == 0; };
    for (;;) {
        if (*n && ascii(*s)) s++, --*n;
        else if (*n >= 3 && wide(s)) s += 3, *n -= 3;
        else if (*n && ascii(s[*n - 1])) --*n;
        else if (*n >= 3 && wide(s + *n - 3)) *n -= 3;
        else return s;
    }
}

struct CaptionMark {
    uint32_t at;        // 文の音が始まる、輪のサンプルの番号
    const char *text;   // 原文の文（削ったあと）
    uint16_t len;
    int deck = 0, page = 0;   // スライドの話す文なら、資料の番号と何ページ目か
};

// 印は m[i % cap] の輪にあり、count 個置いた（古いものは上書きされる）。聞こえている位置 heard に先出し lead を足したところまでに
// 始まった最後の文の番号（m の中の位置）を返す。なければ負。frac には、先出しを足した位置がその文のどこまで来たか（0..1）を入れる。
// ただし、聞こえている位置がまだ文に入っていなければ 0（文の頭は文が替わったときに出るので、後ろを先に出さない）。end は合成し終えたところ
inline int caption_pick(const CaptionMark *m, int count, int cap, uint32_t heard, uint32_t lead, uint32_t end, float *frac) {
    int i = count - 1;
    while (i >= 0 && i >= count - cap && (int32_t)(heard + lead - m[i % cap].at) < 0) i--;
    if (i < 0 || i < count - cap) return -1;
    const CaptionMark &k = m[i % cap];
    int32_t into = (int32_t)(heard - k.at), span = (int32_t)((i + 1 < count ? m[(i + 1) % cap].at : end) - k.at);
    float f = into <= 0 ? 0 : span > 0 ? (float)(into + (int32_t)lead) / (float)span : 1;
    *frac = f > 1 ? 1 : f;
    return i % cap;
}
