// 文字の雨に流す字を、文から飛び飛びに読んで見積もる（jsample.h）。見本の窓（見本の場所から 29 バイトまで）のほかは読まない
#include "jsample.h"
#include "jscan_cls.h"
#include <string.h>

// ---- 役物の Bitap（Shift-And）----
// 型は 31 個（63 ビット）: \n \t 空白 全角空白（空き・切れ目）、。！？!?（文の終わり）、、,（読点）、「『（【([（開き）、」』）】)]（閉じ）、
// ・.（点）、ー（長音）、…、" '（引用）、: ;（コロン）。どこからでも始められる形で、1 バイトごとに
// st = ((st << 1) | kStart) & kMask[kByte[b]]。kEnd のビットが立てば、そのバイトで型が終わった。多バイトの型の頭は UTF-8 の頭のバイトなので、
// 字の途中から一致することはない。表は型の一覧から作り（バイトを、マスクの同じものどうし 35 組にまとめる）、const で flash に置く（591 バイト）
static const uint8_t kByte[256] = {   // バイト → 組（0 はどの型にもないバイト）
    0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    3, 4, 5, 0, 0, 0, 0, 6, 7, 8, 0, 0, 9, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 11, 12, 0, 0, 0, 13,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 14, 0, 15, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    16, 17, 18, 19, 0, 0, 0, 0, 20, 21, 0, 0, 22, 23, 24, 25, 26, 27, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 28,
    0, 0, 0, 0, 0, 0, 29, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 30, 31, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 32, 33, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 34, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};
static const uint64_t kMask[35] = {   // 組 → Bitap のマスク
    0x0000000000000000ull, 0x0000000000000002ull, 0x0000000000000001ull, 0x0000000000000004ull,
    0x0000000000008000ull, 0x0800000000000000ull, 0x1000000000000000ull, 0x0000000200000000ull,
    0x0000800000000000ull, 0x0000000000100000ull, 0x0010000000000000ull, 0x2000000000000000ull,
    0x4000000000000000ull, 0x0000000000010000ull, 0x0000000400000000ull, 0x0001000000000000ull,
    0x02002090824400B0ull, 0x0000000000080800ull, 0x0000000000000100ull, 0x0044000000000000ull,
    0x0000000020000000ull, 0x0000080000000000ull, 0x0000000000800000ull, 0x0000002000000000ull,
    0x0000000004000000ull, 0x0000010000000000ull, 0x0000000100000000ull, 0x0000400000000000ull,
    0x0000000000004000ull, 0x0400000000000000ull, 0x0008000000000000ull, 0x0080040010002400ull,
    0x0100000000000000ull, 0x0022104841220048ull, 0x0000020008001200ull,
};
static const uint64_t kStart = 0x7933924E4933924Full, kEnd = 0x7C99C9272499C927ull, kCodeish = 0x4001800600000000ull;
static const uint8_t kEndInfo[31] = {4, 16, 16, 18, 10, 10, 10, 8, 8, 14, 12, 22, 22, 22, 22, 20, 20, 26, 26, 26, 26, 24, 24, 30, 28, 34, 38, 40, 40, 44, 44};   // 型の終わりのビットの順に: 役物 << 2 | 長さ - 1

static uint16_t hash16(uint32_t x) {
    x ^= x >> 16, x *= 0x7FEB352Du, x ^= x >> 15, x *= 0x846CA68Bu, x ^= x >> 16;
    return (uint16_t)x;
}
static int hexv(uint8_t c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }
static int word(uint8_t c) { return (c | 32) >= 'a' && (c | 32) <= 'z' ? 1 : c >= '0' && c <= '9' ? 2 : c == '_' ? 1 : 0; }   // 1 英字、2 数字

// 字の頭のバイトから、字の長さ
static int utf8_len(uint8_t b) { return b < 0xC0 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4; }

// 頭のバイト（と 2・3 バイト目）だけで系統を決める。役物なら *mark に入れて -1
static int family_of(const uint8_t *s, int *mark) {
    const uint8_t b = s[0];
    if (b < 0x80) {
        if (word(b)) return JSF_ASCII;
        *mark = JSM_OTHER;   // 表にない ASCII の記号（# $ % & * + - / < = > @ \ ^ _ ` { | } ~）
        return -1;
    }
    if (b == 0xE3) {
        const int v = (s[1] << 8 | s[2]) & 0xFFFF;
        if (v >= 0x8180 && v <= 0x829F) return JSF_HIRA;
        if (v >= 0x82A0 && v <= 0x83BF) return JSF_KATA;
        if (s[1] == 0x80) { *mark = JSM_OTHER; return -1; }   // ほかの和文の約物（〜 など）
    }
    if (b >= 0xE4 && b <= 0xE9) return JSF_KANJI;
    if (b == 0xE2 && s[1] == 0x80) { *mark = JSM_OTHER; return -1; }   // “ ” — など
    return JSF_SYMBOL;   // 絵文字（F0）、ほかの記号
}

// \uXXXX の中身から系統（役物なら -1）
static int family_of_cp(uint32_t cp, int *mark) {
    if (cp < 0x80) { uint8_t c = (uint8_t)cp; return family_of(&c, mark); }
    if (cp >= 0x3040 && cp <= 0x309F) return JSF_HIRA;
    if (cp >= 0x30A0 && cp <= 0x30FF && cp != 0x30FB && cp != 0x30FC) return JSF_KATA;
    if (cp >= 0x4E00 && cp <= 0x9FFF) return JSF_KANJI;
    if (cp == 0x3001) *mark = JSM_COMMA;
    else if (cp == 0x3002 || cp == 0xFF01 || cp == 0xFF1F) *mark = JSM_STOP;
    else if (cp == 0x3000) *mark = JSM_SPACE;
    else if ((cp >= 0x3000 && cp <= 0x303F) || (cp >= 0x2000 && cp <= 0x206F) || (cp >= 0xFF00 && cp <= 0xFF0F) || cp == 0x30FB || cp == 0x30FC)
        *mark = JSM_OTHER;
    else return JSF_SYMBOL;
    return -1;
}

typedef struct { jsg_t *out; int n, max; } sink_t;
static void put(sink_t *k, int kind, int family, int cls, int mark, uint16_t seed) {
    if (k->n < k->max) k->out[k->n++] = (jsg_t){(uint8_t)kind, (uint8_t)family, (uint8_t)cls, (uint8_t)mark, seed};
}
// 役物を、出す字にする。。！？は長い空き（文の終わり）、、と空白は 1 字の空き、改行は列の切れ目、かっこなどは小さい点
static void put_mark(sink_t *k, int mark, int cls) {
    if (mark == JSM_NL) put(k, JSG_BREAK, JSF_SYMBOL, cls, mark, 0);
    else if (mark == JSM_STOP) for (int i = 0; i < 3; i++) put(k, JSG_GAP, JSF_SYMBOL, cls, mark, 0);
    else if (mark == JSM_COMMA || mark == JSM_SPACE) put(k, JSG_GAP, JSF_SYMBOL, cls, mark, 0);
    else put(k, JSG_MARK, JSF_SYMBOL, cls, mark, 0);
}


static uint32_t decode(const uint8_t *s, int len) {
    if (len == 1) return s[0];
    uint32_t cp = s[0] & (0x7F >> len);
    for (int i = 1; i < len; i++) cp = cp << 6 | (s[i] & 0x3F);
    return cp;
}

// 窓（字の頭から 16 バイト。jscan の 1 段目に渡すので 16 バイト境界に写す）と、Bitap で見つけたもの
typedef struct {
    uint8_t w[32] __attribute__((aligned(16)));   // 後ろの 16 バイトは 0（1 つ先を見ても外へ出ない）
    int wn;
    uint8_t mend[16], mlen[16];   // バイト j で終わる役物と、その長さ
    uint32_t bs;                  // ビット j: \ がある
} win_t;

static int esc_u(const win_t *v, int j, uint32_t *cp) {   // w[j] からの \uXXXX
    if (j + 6 > v->wn || v->w[j + 1] != 'u') return 0;
    uint32_t x = 0;
    for (int i = 2; i < 6; i++) {
        const int h = hexv(v->w[j + i]);
        if (h < 0) return 0;
        x = x << 4 | (uint32_t)h;
    }
    *cp = x;
    return 1;
}

// 地の文: 役物を覚えながら、系統を決める字まで進む（境目から 8 バイトまで）。跳んだバイトは、その系統の字の数に直す
static void prose(sink_t *k, jsample_state *st, const win_t *v, int span, int behind) {
    int j = 0, fam = -1, bpc = 1, last = 1;
    uint32_t cp = 0;
    while (j < v->wn && j <= 8) {
        const uint8_t b = v->w[j];
        int len = utf8_len(b), mk = 0, f = -1;
        if ((v->bs >> j) & 1 && j + 1 < v->wn) {   // JSON のエスケープ（\n \t \" \uXXXX）
            const uint8_t e = v->w[j + 1];
            len = 2;
            if (e == 'n') mk = JSM_NL;
            else if (e == 't') mk = JSM_SPACE;
            else if (e == '"') mk = JSM_QUOTE;
            else if (esc_u(v, j, &cp)) len = 6, f = family_of_cp(cp, &mk);
            else mk = JSM_OTHER;
        } else if (j + len > v->wn) break;
        else if (v->mend[j + len - 1] && v->mlen[j + len - 1] == len) mk = v->mend[j + len - 1];
        else if ((f = family_of(v->w + j, &mk)) >= 0) cp = decode(v->w + j, len);
        if (f >= 0) { fam = f, bpc = len; break; }
        if (j < span) put_mark(k, mk, JSC_TEXT);
        j += len, last = len;
    }
    const int found = fam >= 0;
    if (!found) {   // 系統は前の見本のもの。1 字のバイト数は、その系統のものと見えた役物のものの大きいほう
        fam = st->family, bpc = fam == JSF_ASCII ? 1 : fam == JSF_SYMBOL ? 4 : 3;
        if (bpc < last) bpc = last;
    }
    // 跳んだバイト（前の見本の範囲の終わりから）を字の数に直す。割り切れない分は次へ持ち越す
    const int rest = span + behind - j + st->carry;
    int count = rest > 0 ? rest / bpc : 0;
    st->carry = (uint8_t)(rest > 0 ? rest % bpc : 0);
    if (found && j < span && count < 1) count = 1, st->carry = 0;
    if (count > 48) count = 48;
    for (int q = 0; q < count; q++)   // 見えた字はそのコードポイントの形、跳んだ分は見えた字と通し番号から
        put(k, JSG_CHAR, fam, JSC_TEXT, 0, q == 0 && found ? hash16(cp) : hash16(cp * 2654435761u + st->n + (uint32_t)q));
    st->n = (uint16_t)(st->n + count);
    st->family = (uint8_t)fam;
}

// コード: 文からは読まず、形だけ作る（小さな画面では字は読めないので、エディターのミニマップのような、コードらしい形だけ）。
// 行の種類をマルコフ連鎖で選ぶ（呼び出し 4 割・代入 3 割・定義・注釈・空の行。前が定義なら次は中身）。行の中の塊は種類ごとの型から:
//   呼び出し  名前.名前(引数) / 名前(引数) / 名前.名前.名前(引数)
//   代入      名前 = 名前 / 数 / 文字列 / 名前.名前(引数)
//   定義      予約語 名前(引数)、次の行から 1 段深い
//   注釈      長い注釈の語
// 引数は '(' の印を数字の数だけ（雨の側で細い帯にする）、. と = は 1 つの印。字下げは 4 行に 1 回ほど 1 段戻る（3 段まで）。
// 窓で見えた改行の字下げ（空白 4 つで 1 段）は、今の行を終えたところで次の行に使う。分岐を少なく、表を引いて決める
enum { L_CALL, L_ASSIGN, L_DEF, L_CMT, L_BLANK };
static const struct {
    uint8_t kind[2][16];              // 行の種類（16 の枠。[1] は定義の次の行）
    uint8_t at[5], vars[5];           // 種類ごとの型の場所（kTpl の何番目）と、選べる型の数 - 1（2 のべき - 1）
    char tpl[54];                     // 型。字は塊の番号（下の表の順）: 0 予約語 1 名前 2 数 3 文字列 4 引数 5 注釈 6 空き 7 . 8 =
    uint8_t cls[9], lmin[9], lvar[9]; // 塊ごとの字の役、字の数 lmin + 0〜lvar-1
    char sym[9];                      // 印の字（0 は英数）
} kGen = {{{0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 2, 2, 3, 3, 4}, {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 3, 3}},
          {0, 4, 8, 9, 10}, {3, 3, 0, 0, 0},
          "1714/14/171714/14/16861/16862/16863/16861714/0614/5//",
          {JSC_KEYWORD, JSC_IDENT, JSC_NUMBER, JSC_STRING, JSC_PUNCT, JSC_COMMENT, JSC_TEXT, JSC_PUNCT, JSC_PUNCT},
          {2, 3, 1, 3, 2, 10, 1, 1, 1}, {3, 8, 3, 6, 5, 21, 1, 1, 1}, {0, 0, 0, 0, '(', 0, 0, '.', '='}};
static const uint8_t kTplAt[11] = {0, 5, 8, 15, 18, 24, 30, 36, 45, 50, 52};   // 型の番号 → kGen.tpl の場所

static int roll(jsample_state *st, int salt) { return hash16((uint32_t)st->n * 0x9E3779B1u + (uint32_t)salt * 0x85EBCA6Bu + st->seed); }
static void new_line(jsample_state *st, int seen) {   // seen: 窓で見えた字下げ（空白の数。-1 は見えていない）
    const int r = roll(st, 1), def = st->kind == L_DEF;
    int ind = seen >= 0 ? seen / 4 : st->ind + def - ((r >> 4 & 3) == 0);
    ind = ind < 0 ? 0 : ind > 3 ? 3 : ind;
    const int kind = kGen.kind[def][r & 15];
    st->kind = (uint8_t)kind, st->ind = (uint8_t)ind, st->wait = 0, st->col = 0;
    st->state = kTplAt[kGen.at[kind] + (r >> 6 & kGen.vars[kind])];
    st->tok = JSC_TEXT, st->sym = 0, st->left = (uint8_t)(ind * 2);   // 字下げは空き（1 段 2 字）
}
// 次の 1 字。返すのは字の役（JSC_TEXT は空き、JSC_PUNCT は *seed の印）か、行の終わりの -1
static int gen_cell(jsample_state *st, uint16_t *seed) {
    const int r = roll(st, 2);
    if (!st->left) {   // 次の塊
        const int c = kGen.tpl[st->state] - '0';
        if (c < 0) return -1;   // / で行の終わり
        st->state++;
        st->tok = kGen.cls[c], st->sym = (uint8_t)kGen.sym[c], st->left = (uint8_t)(kGen.lmin[c] + ((r >> 2 & 15) * kGen.lvar[c] >> 4));
    }
    st->left--, st->col++;
    *seed = (uint16_t)(st->sym ? st->sym : st->tok == JSC_NUMBER ? '0' + r % 10 : 'a' + r % 26);
    return st->tok == JSC_COMMENT && st->left && r % 5 == 0 ? JSC_TEXT : st->tok;   // 注釈の語の間は空き
}
static void code(sink_t *k, jsample_state *st, const win_t *v, int span) {
    int at[4], ind[4], m = 0;   // 窓で見えた改行の場所と、その後ろの字下げ（空白は 1、タブは 4）
    for (int j = 0; j < v->wn && j < span && m < 4; j++) {
        const int esc = (v->bs >> j) & 1;
        if (v->w[j] != '\n' && !(esc && v->w[j + 1] == 'n')) continue;
        int e = j + (esc ? 2 : 1), s = 0;
        for (;;) {
            if (e < v->wn && v->w[e] == ' ') s++, e++;
            else if (e < v->wn && v->w[e] == '\t') s += 4, e++;
            else if (e + 1 < v->wn && ((v->bs >> e) & 1) && v->w[e + 1] == 't') s += 4, e += 2;
            else break;
        }
        at[m] = j, ind[m++] = s, j = e - 1;
    }
    st->seed = (uint16_t)hash16(st->seed ^ (uint32_t)v->w[0] << 8 ^ v->w[1] ^ (uint32_t)v->w[2] << 16);   // 返事ごとに違う並び
    const int count = span < 48 ? span : 48;
    for (int q = 0, a = 0; q < count; q++) {
        if (a < m && q >= at[a]) st->wait = (uint8_t)(ind[a++] + 1);   // 見えた改行: 今の行を終えたら、その字下げで次の行
        uint16_t seed = 0;
        const int cls = gen_cell(st, &seed);
        st->n++;
        if (cls < 0) {   // 改行
            put(k, JSG_BREAK, JSF_CODE, JSC_IDENT, JSM_NL, 0);
            new_line(st, st->wait - 1);
            continue;
        }
        if (cls == JSC_TEXT) put(k, JSG_GAP, JSF_CODE, JSC_IDENT, JSM_SPACE, 0);
        else put(k, JSG_CHAR, JSF_CODE, cls, 0, seed);
    }
}

// コードらしさ（窓の中だけ）: " と { } [ ] , : の数、; ( ) [ ] の数、ほかの記号（下の kSym）の数、改行のあとの 2 つ以上の空白（字下げ）は 3
static int code_score(const win_t *v, const jscan_cls_t *c, uint64_t codeish_hits) {
    static const uint64_t kSym[2] = {0x7000AC6800000000ull, 0x3800000180000000ull};   // =`#*<>+-/|&%_{} のビット
    int s = __builtin_popcount(c->op & 0xFFFF) + __builtin_popcount(c->q & 0xFFFF) + (int)codeish_hits;
    for (int j = 0; j < v->wn; j++) {
        const uint8_t b = v->w[j];
        s += b < 128 && ((kSym[b >> 6] >> (b & 63)) & 1);
        const int nl = b == '\n' ? 1 : ((v->bs >> j) & 1) && v->w[j + 1] == 'n' ? 2 : 0;
        if (nl && j + nl + 1 < v->wn && v->w[j + nl] == ' ' && v->w[j + nl + 1] == ' ') s += 3;
    }
    return s;
}

int jsample(jsample_state *st, const char *text, int bytes, int stride, jsg_t *out, int max) {
    const uint8_t *p = (const uint8_t *)text;
    sink_t k = {out, 0, max};
    if (stride < 1) stride = 1;
    for (int at = 0; at < bytes && k.n < max; at += stride) {
        int i = at;
        for (int r = 0; r < 3 && i < bytes && (p[i] & 0xC0) == 0x80; r++) i++;   // 字の頭に合わせる（続きのバイトは 3 つまで）
        for (int r = 1; r <= 5 && r <= i; r++)   // JSON のエスケープ（\n や \uXXXX）の途中なら、その後ろへ（前の 5 バイトまで）
            if (p[i - r] == '\\') {
                if (r == 1 || p[i - r + 1] == 'u') i = i - r + (p[i - r + 1] == 'u' ? 6 : 2);
                break;
            }
        const int end = at + stride < bytes ? at + stride : bytes;
        if (i >= end) continue;
        win_t v;   // 読むのはここだけ: p[at - 5, at + 24) のうちの、最大 29 バイト
        v.wn = bytes - i < 16 ? bytes - i : 16;
        memcpy(v.w, p + i, (size_t)v.wn);
        memset(v.w + v.wn, 0, sizeof v.w - (size_t)v.wn);
        memset(v.mend, 0, sizeof v.mend);
        jscan_cls_t c;   // jscan の 1 段目（実機は PIE）: \ と " の位置と、{ } [ ] , : の位置
        jscan_cls(v.w, &c);
        v.bs = c.bs;
        uint64_t sm = 0, hits = 0;
        for (int j = 0; j < v.wn; j++) {   // 役物の Bitap
            sm = ((sm << 1) | kStart) & kMask[kByte[v.w[j]]];
            const uint64_t h = sm & kEnd;
            if (!h) continue;
            const int e = __builtin_ctzll(h), info = kEndInfo[__builtin_popcountll(kEnd & ((1ull << e) - 1))];
            v.mend[j] = (uint8_t)(info >> 2), v.mlen[j] = (uint8_t)((info & 3) + 1);
            hits += (h & kCodeish) != 0;
        }
        const int score = code_score(&v, &c, hits), was = st->code > 0;
        // 記号の多い窓（4 以上）でコードに入る。コードの中は、記号の少ない窓（2 未満）が 4 つ続くまでコードのまま
        st->code = (uint8_t)(score >= 4 || (st->code && score >= 2) ? 4 : st->code ? st->code - 1 : 0);
        if (st->code && was) {   // コードらしい見本が 2 つ続いた: 呼んだ側への印（コードの抜き出しは、印があるときだけ呼んだ側がする）
            if (!st->hint) st->hint_at = st->last;
            if (st->hint < 0xFFFF) st->hint++;
        }
        st->last = st->fed + (uint32_t)i;
        if ((st->code > 0) != was) put(&k, JSG_BREAK, st->code ? JSF_CODE : JSF_SYMBOL, JSC_TEXT, JSM_NL, 0), new_line(st, 0);
        if (st->code) code(&k, st, &v, end - i);
        else prose(&k, st, &v, end - i, i - at);
    }
    st->fed += (uint32_t)bytes;
    return k.n;
}
