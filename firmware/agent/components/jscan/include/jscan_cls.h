// jscan の 1 段目の分類（docs/jscan-spec.md の 7.1・7.7）。16 バイトから、1 バイト 1 ビットのマスクを作る。
// ビット i は p[i]。下位 16 ビットだけを使う。p は 16 バイトに揃っていること（4.7）
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t q;      // "
    uint32_t bs;     // \ .
    uint32_t op;     // { } [ ] , :
    uint32_t sep;    // op と " と 0x20 以下（空白の判定を 1 回の比較にした形。7.7 の (c)）
    uint32_t ctrl;   // 0x20 未満
} jscan_cls_t;

void jscan_cls_scalar(const uint8_t *p, jscan_cls_t *out);
uint32_t jscan_stop_scalar(const uint8_t *p);   // 止まる字（" か \ か 0x20 未満）。K2
uint32_t jscan_stop_scan_scalar(const uint8_t *p, uint32_t n);   // jscan_stop_scan_pie のスカラー版

// jscan.c の 1 段目が使う版。true（ふだん）: 実機は PIE 版の分類で、文字列の中の速い道（7.7 の (e)）も使う。
// false: スカラー版の分類だけで、速い道も使わない（実機の試験で、速い版と比べる素朴な版にする）
extern bool jscan_fast;

#if defined(__XTENSA__)
// PIE 版（jscan_pie.S）。結果はスカラー版と同じ
void jscan_cls_pie(const uint8_t *p, jscan_cls_t *out);
uint32_t jscan_stop_pie(const uint8_t *p);
// p から n 個の 16 バイトを順に見て、止まる字を含む最初の 16 バイトの番号を返す。なければ n（文字列の中の速い道）
uint32_t jscan_stop_scan_pie(const uint8_t *p, uint32_t n);

// 実機の試験（console の "jscan"）: PIE とスカラーの一致と、サイクル数。結果は 1 行の JSON で出す
void jscan_probe_start(void);
#endif

static inline void jscan_cls(const uint8_t *p, jscan_cls_t *out) {
#if defined(__XTENSA__)
    if (jscan_fast) { jscan_cls_pie(p, out); return; }
#endif
    jscan_cls_scalar(p, out);
}

static inline uint32_t jscan_stop_scan(const uint8_t *p, uint32_t n) {
#if defined(__XTENSA__)
    return jscan_stop_scan_pie(p, n);
#else
    return jscan_stop_scan_scalar(p, n);
#endif
}

#ifdef __cplusplus
}
#endif
