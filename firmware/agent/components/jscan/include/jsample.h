// 文字の雨（face3d の考え中の背景）に流す字を、UTF-8 の文から飛び飛びに読んで見積もる。確保なし。face3d にも ESP-IDF にも依存しない。
// 文は見本の窓のほかは読まない: stride バイトごとに跳び、字の頭に合わせて、そこから 16 バイトの窓だけを見る
// （1 つの見本が読むのは、見本の場所の前 5 バイトから後ろ 24 バイトまでの、最大 29 バイト。手間は見本の数に比例する）。
// 地の文: 窓の頭の字の系統（英数・ひらがな・カタカナ・漢字・記号）を決め、跳んだバイト数をその系統の 1 字のバイト数で割った
// 数だけ、同じ系統の字を出す。改行・空白・句読点・かっこ（役物）は Bitap で見つけ、系統は先（8 バイトまで）の字のものを使う。
// コード: 窓の記号の多さ（" { } [ ] , : ; ( ) = ` など と、改行のあとの字下げ）で決め、行は文を読まずに、行の種類のマルコフ連鎖と種類ごとの塊の型で形だけ作る。
// 窓で見えた改行と字下げだけは、その場所に置く。JSF_CODE の印（JSC_PUNCT）の seed は . = (（( は引数）
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { JSG_CHAR, JSG_GAP, JSG_BREAK, JSG_MARK };                       // 出す字の種類: 字・1 字の空き・列の切れ目・役物の小さい点
enum { JSF_ASCII, JSF_HIRA, JSF_KATA, JSF_KANJI, JSF_SYMBOL, JSF_CODE }; // 字の形の系統（JSF_CODE はコードの中の英数と記号）
enum { JSC_TEXT, JSC_IDENT, JSC_KEYWORD, JSC_STRING, JSC_NUMBER, JSC_COMMENT, JSC_PUNCT };   // コードの字の役（地の文は JSC_TEXT）
// 役物。JSG_MARK の形と、JSG_GAP・JSG_BREAK を出した元
enum { JSM_NONE, JSM_NL, JSM_STOP, JSM_COMMA, JSM_SPACE, JSM_OPEN, JSM_CLOSE, JSM_DOT, JSM_BAR, JSM_ELLIPSIS, JSM_QUOTE, JSM_COLON, JSM_OTHER };

// seed: 字の形を選ぶ種。同じ字（同じコードポイント）は同じ種。JSF_CODE は作った英数・記号のバイト
typedef struct jsg { uint8_t kind, family, cls, mark; uint16_t seed; } jsg_t;

typedef struct {        // 続けて呼ぶときに引き継ぐもの（はじめは 0 で埋める）。文の中身（文字列の中か、など）は持たない
    uint8_t family;     // 最後に見た字の系統（役物しか見えなかった見本で使う）
    uint8_t code;       // コードの中（0 でなければ。記号の少ない窓が続くと 1 つずつ減る）
    uint8_t carry;      // 字の数に直しきれなかったバイト
    uint8_t tok, sym, left, kind, state, col, ind, wait;   // コードの形: 今の塊の役と印と残り、行の種類、型の中の場所、行の中の場所、字下げの段、見えた改行の字下げ + 1
    uint16_t seed;      // コードの連鎖の種（見本の窓で変わる）
    uint16_t n;         // 出した字の数（形の種に混ぜる）
    uint16_t hint;      // 印: コードらしい見本が続いた回数（0 ならコードはまず混ざっていない）
    uint32_t hint_at;   // 印があるとき、最初にコードらしい見本の場所（はじめに渡した文の頭から数えたバイト）
    uint32_t fed, last; // これまでに渡されたバイト数、前の見本の場所
} jsample_state;

// text[0, bytes) を stride バイトごとに読み、out に最大 max 個の字を書いて、その数を返す。続けて呼ぶと、文は前の続きとみなす。
// 呼んだあと st->hint が 0 でなければ、コード（``` の区切りなど）がおそらく st->hint_at の近くから混ざっている。
// 正確な抜き出しは、そのときだけ呼んだ側がする（地の文だけの返事は探さずにすむ）
int jsample(jsample_state *st, const char *text, int bytes, int stride, jsg_t *out, int max);

#ifdef __cplusplus
}
#endif
