// 英単語をカタカナの読みに置き換える。形と約束は include/en_kana.h
#include "en_kana.h"

#include <string.h>

int jdict_inflate(uint8_t *dst, size_t dst_n, const uint8_t *src, size_t src_n);   // 展開したバイト数。壊れていれば負

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

int en_kana_open(en_kana_t *e, const uint8_t *b, size_t n, en_kana_buf_t *buf)
{
    if (n < 24 || memcmp(b, "EKZ1", 4) != 0) return -1;
    e->n_words = rd32(b + 4);
    e->n_chunks = rd32(b + 8);
    e->chunk_words = rd32(b + 12);
    e->heads_len = rd32(b + 20);
    if (e->n_words == 0 || e->chunk_words == 0 || rd32(b + 16) > EN_KANA_RAW_MAX
        || e->n_chunks != (e->n_words + e->chunk_words - 1) / e->chunk_words) return -1;
    uint64_t at = 24 + 4ull * (2ull * e->n_chunks + 1);
    if (at + e->heads_len > n) return -1;
    e->offs = b + 24;
    e->heads_at = e->offs + 4 * (e->n_chunks + 1);
    e->heads = b + at;
    e->data = e->heads + e->heads_len;
    if (rd32(e->offs) != 0) return -1;
    for (uint32_t i = 0; i < e->n_chunks; i++) {   // 塊の位置は増えていく。頭の語は領域に収まり、長すぎない
        uint32_t h = rd32(e->heads_at + 4 * i);
        if (rd32(e->offs + 4 * i) >= rd32(e->offs + 4 * (i + 1)) || h >= e->heads_len || e->heads[h] == 0
            || e->heads[h] > EN_KANA_MAX_WORD || (uint64_t)h + 1 + e->heads[h] > e->heads_len) return -1;
    }
    e->data_len = rd32(e->offs + 4 * e->n_chunks);
    if (at + e->heads_len + e->data_len > n) return -1;
    e->buf = buf;
    buf->chunk = UINT32_MAX;
    return 0;
}

// 塊 c の頭の語と q を比べる（strcmp と同じ符号）
static int cmp_head(const en_kana_t *e, uint32_t c, const char *q, size_t qn)
{
    const uint8_t *p = e->heads + rd32(e->heads_at + 4 * c);
    size_t s = p[0], m = s < qn ? s : qn;
    int r = memcmp(p + 1, q, m);
    return r ? r : (s > qn) - (s < qn);
}

int en_kana_lookup(const en_kana_t *e, const char *word, size_t n, char *out, size_t out_n)
{
    char q[EN_KANA_MAX_WORD];
    if (n == 0 || n > sizeof q) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = word[i];
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c < 'a' || c > 'z') return 0;
        q[i] = c;
    }
    uint32_t lo = 0, hi = e->n_chunks;                   // 頭の語が q 以下の、最後の塊
    while (hi - lo > 1) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (cmp_head(e, mid, q, n) <= 0) lo = mid; else hi = mid;
    }
    en_kana_buf_t *b = e->buf;
    if (b->chunk != lo) {                                // 続けて同じ塊を引くなら展開しない
        uint32_t c0 = rd32(e->offs + 4 * lo), c1 = rd32(e->offs + 4 * (lo + 1));
        b->chunk = UINT32_MAX;                           // 失敗したら、どの塊も持っていない
        int r = jdict_inflate(b->raw, sizeof b->raw, e->data + c0, c1 - c0);
        if (r <= 0) return 0;
        b->len = (uint32_t)r;
        b->chunk = lo;
    }
    const uint8_t *p = b->raw, *end = b->raw + b->len;
    char w[EN_KANA_MAX_WORD];
    size_t wn = 0;
    while (p + 2 <= end) {
        size_t pre = p[0], s = p[1];
        if (pre > wn || pre + s > sizeof w || p + 3 + s > end || p + 3 + s + p[2 + s] > end) return 0;   // 壊れている
        memcpy(w + pre, p + 2, s);
        wn = pre + s;
        const uint8_t *k = p + 3 + s;
        size_t kn = p[2 + s];
        int c = memcmp(w, q, wn < n ? wn : n);
        if (c == 0) c = (wn > n) - (wn < n);
        if (c > 0) return 0;                             // 昇順なので、もう出てこない
        if (c == 0) {
            if (3 * kn + 1 > out_n) return -1;
            for (size_t i = 0; i < kn; i++) {            // U+30A0 + k[i] を UTF-8 に
                unsigned cp = 0x30A0u + k[i];
                out[3 * i] = (char)0xE3;
                out[3 * i + 1] = (char)(0x80 | ((cp >> 6) & 0x3F));
                out[3 * i + 2] = (char)(0x80 | (cp & 0x3F));
            }
            out[3 * kn] = 0;
            return (int)(3 * kn);
        }
        p = k + kn;
    }
    return 0;
}

static int is_upper(char c) { return c >= 'A' && c <= 'Z'; }
static int is_alpha(char c) { return is_upper(c) || (c >= 'a' && c <= 'z'); }
static int is_digit(char c) { return c >= '0' && c <= '9'; }
static int is_caps(const char *s, size_t n)   // 1 文字か全部大文字（PC・API）
{
    size_t up = 0;
    for (size_t i = 0; i < n; i++) up += is_upper(s[i]);
    return n == 1 || up == n;
}

static const char *const LETTER[26] = {"エー", "ビー", "シー", "ディー", "イー", "エフ", "ジー", "エイチ", "アイ", "ジェー",
    "ケー", "エル", "エム", "エヌ", "オー", "ピー", "キュー", "アール", "エス", "ティー", "ユー", "ブイ", "ダブリュー",
    "エックス", "ワイ", "ゼット"};
static const char *const DIGIT[10] = {"ゼロ", "ワン", "ツー", "スリー", "フォー", "ファイブ", "シックス", "セブン", "エイト", "ナイン"};
static const char *const SHORT[][2] = {{"t", "ト"}, {"m", "ム"}, {"d", "ド"}, {"re", "ア"}, {"ll", "ル"}, {"ve", "ヴ"}};

static int put(const char *s, size_t n, char *out, size_t out_n, size_t *o)
{
    if (*o + n + 1 > out_n) return -1;
    memcpy(out + *o, s, n);
    *o += n;
    return 0;
}

// 英字だけの片。1 文字・全部大文字は、spell なら 1 字ずつ英字の名前で読み、でなければそのまま（読み上げの辞書が読む）。
// ほかは引き、なければそのまま
static int put_word(const en_kana_t *e, const char *s, size_t n, int spell, char *out, size_t out_n, size_t *o)
{
    if (is_caps(s, n)) {
        for (size_t i = 0; spell && i < n; i++)
            if (put(LETTER[(s[i] | 0x20) - 'a'], strlen(LETTER[(s[i] | 0x20) - 'a']), out, out_n, o) < 0) return -1;
        return spell ? 0 : put(s, n, out, out_n, o);
    }
    int k = en_kana_lookup(e, s, n, out + *o, out_n - *o);
    if (k < 0) return -1;
    *o += (size_t)k;
    return k ? 0 : put(s, n, out, out_n, o);
}

// 英字だけの続き。全体で引き、なければキャメルケースの境目で分ける: 小文字のあとの大文字（Git|Hub）と、
// 続く大文字の最後の 1 つの前（XML|Writer）
static int put_run(const en_kana_t *e, const char *s, size_t n, int spell, char *out, size_t out_n, size_t *o)
{
    int k = is_caps(s, n) ? 0 : en_kana_lookup(e, s, n, out + *o, out_n - *o);
    if (k < 0) return -1;
    if (k > 0) { *o += (size_t)k; return 0; }
    for (size_t a = 0, b = 1; b <= n; b++) {
        if (b < n && !(is_upper(s[b]) && (!is_upper(s[b - 1]) || (b + 1 < n && !is_upper(s[b + 1]))))) continue;
        if (put_word(e, s + a, b - a, spell, out, out_n, o) < 0) return -1;
        a = b;
    }
    return 0;
}

// 英字と語の中の ' 。X's は ' を抜いて引き（複数形と同じ音: men's → mens）、なければ X の読み + ズ。
// 短縮（n't・'m・'d・'re・'ll・'ve）は X の読みに音を足す（won't → ウォン + ト）。知らない ' はそのまま
static int put_quoted(const en_kana_t *e, const char *s, size_t n, int spell, char *out, size_t out_n, size_t *o)
{
    const char *q = memchr(s, '\'', n);
    if (!q) return put_run(e, s, n, spell, out, out_n, o);
    size_t h = (size_t)(q - s), t = n - h - 1;
    char w[EN_KANA_MAX_WORD];
    if (t == 1 && (q[1] | 0x20) == 's') {   // 全部大文字は引かない（配布のデータは略語を誤る: urls → ウルス）
        int k = 0;
        if (!is_caps(s, h) && h < sizeof w) {
            memcpy(w, s, h);
            w[h] = 's';
            k = en_kana_lookup(e, w, h + 1, out + *o, out_n - *o);
        }
        if (k < 0) return -1;
        if (k > 0) { *o += (size_t)k; return 0; }
        return put_run(e, s, h, spell, out, out_n, o) < 0 ? -1 : put("ズ", strlen("ズ"), out, out_n, o);
    }
    for (size_t i = 0; i < sizeof SHORT / sizeof SHORT[0]; i++) {
        if (strlen(SHORT[i][0]) != t) continue;
        size_t c = 0;
        while (c < t && (q[1 + c] | 0x20) == SHORT[i][0][c]) c++;
        if (c == t)
            return put_run(e, s, h, spell, out, out_n, o) < 0 ? -1 : put(SHORT[i][1], strlen(SHORT[i][1]), out, out_n, o);
    }
    if (put_run(e, s, h, spell, out, out_n, o) < 0 || put("'", 1, out, out_n, o) < 0) return -1;
    return put_quoted(e, q + 1, t, spell, out, out_n, o);
}

// 1 語（英字で始まり、英字・数字・英字に挟まれた ' が続く）。英字に挟まれた 1 桁の数字（k8s・log4j・y2k）は英語で読み、
// その語の 1 文字・全部大文字の片も 1 字ずつ読む（ケーエイトエス）。ほかの数字（esp32・mp3）はそのまま
static int put_token(const en_kana_t *e, const char *s, size_t n, char *out, size_t out_n, size_t *o)
{
    int eng = 0;
    for (size_t i = 1; i + 1 < n; i++) eng |= is_digit(s[i]) && !is_digit(s[i - 1]) && !is_digit(s[i + 1]);
    for (size_t a = 0, b; a < n; a = b) {
        int d = is_digit(s[a]);
        for (b = a; b < n && is_digit(s[b]) == d; b++) {}
        int r = !d ? put_quoted(e, s + a, b - a, eng, out, out_n, o)
              : (eng && b - a == 1 && b < n) ? put(DIGIT[s[a] - '0'], strlen(DIGIT[s[a] - '0']), out, out_n, o)
                                             : put(s + a, b - a, out, out_n, o);
        if (r < 0) return -1;
    }
    return 0;
}

int en_kana_convert(const en_kana_t *e, const char *in, char *out, size_t out_n)
{
    size_t o = 0, i = 0, len = strlen(in);
    if (out_n == 0) return -1;
    while (i < len) {
        if (!is_alpha(in[i])) {
            if (put(in + i++, 1, out, out_n, &o) < 0) return -1;
            continue;
        }
        size_t j = i + 1;
        while (j < len && (is_alpha(in[j]) || is_digit(in[j]) ||
                           (in[j] == '\'' && is_alpha(in[j - 1]) && j + 1 < len && is_alpha(in[j + 1])))) j++;
        if (put_token(e, in + i, j - i, out, out_n, &o) < 0) return -1;
        i = j;
    }
    out[o] = 0;
    return (int)o;
}
