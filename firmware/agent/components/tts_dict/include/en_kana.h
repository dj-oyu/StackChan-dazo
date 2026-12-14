// 英単語をカタカナの読みに置き換える（読み上げの辞書を引く前に使う）。
// 辞書は agent/en_kana_pack.py が作る（VOICEVOX の kanalizer-dataset と agent/en_kana_extra.tsv）。形（数は little endian）:
//   "EKZ1" / 語の数 u32 / 塊の数 u32 / 塊の語の数 u32（本物は 256）/ 塊を展開した長さの最大 u32 / 頭の語の領域の長さ u32
//   / 塊の位置 u32 × (塊の数 + 1)（塊のデータの先頭から）/ 頭の語の位置 u32 × 塊の数（頭の語の領域の先頭から）
//   / 頭の語の領域（[長さ u8][語]）/ 塊のデータ（塊ごとの raw deflate）
//   語は英小文字だけで、昇順。塊を展開すると [前の語と共通の頭の長さ u8][残りの長さ u8][残り][読みの長さ u8][読み] が並ぶ。
//   塊の先頭の語は共通の頭を持たない。頭の語は展開せずに読めるので、二分探索で塊を決めてから 1 つだけ展開する。
//   読みは 1 字 1 バイトで、文字は U+30A0 + その値
// 辞書は mmap したまま読む。展開先（en_kana_buf_t）は呼ぶ側が渡し、最後に展開した塊を覚えて使い回す。動的メモリは使わない。
// 展開は jdict_inflate（本体は tts_inflate.c の ROM の tinfl、PC のテストは test/host/inflate.zig）。1 つのタスクからだけ呼ぶ
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EN_KANA_MAX_WORD 64     // これより長い語は引かない
#define EN_KANA_RAW_MAX 8192u   // 塊を展開した長さの上限

typedef struct {
    uint32_t chunk, len;            // いま raw にある塊（ないなら UINT32_MAX）と、展開した長さ
    uint8_t raw[EN_KANA_RAW_MAX];
} en_kana_buf_t;

typedef struct {
    const uint8_t *offs, *heads_at, *heads, *data;
    uint32_t n_words, n_chunks, chunk_words, heads_len, data_len;
    en_kana_buf_t *buf;
} en_kana_t;

// 開く。n は読んでよい上限（区画の大きさでよい）。buf は展開先。0 で成功、負なら形が壊れている
int en_kana_open(en_kana_t *e, const uint8_t *blob, size_t n, en_kana_buf_t *buf);

// 英単語 word[0..n) の読みを UTF-8 で out に書く。大文字でも引ける。
// 書いたバイト数を返す。辞書にない・塊が壊れていれば 0、out に入りきらなければ負
int en_kana_lookup(const en_kana_t *e, const char *word, size_t n, char *out, size_t out_n);

// 文の中の英単語を読みに置き換えて out に書く（NUL で終わる）。1 文字の語と全部大文字の語（PC・API）は
// そのまま残す（読み上げの辞書が 1 字ずつ読む）。語全体が辞書になければ、キャメルケースの境目で分けて引く。
// 辞書に足さずに規則で読むもの: 英字に挟まれた 1 桁の数字は英語で読み、その語の 1 文字・全部大文字の片は英字の名前で読む
// （k8s → ケーエイトエス）。's は ' を抜いて引き（men's → メンズ）、短縮は音を足す（won't → ウォント）。
// 辞書にない語はそのまま。書いたバイト数を返す。入りきらなければ負
int en_kana_convert(const en_kana_t *e, const char *in, char *out, size_t out_n);

#ifdef __cplusplus
}
#endif
