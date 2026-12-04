// 1 段目の分類のスカラー版。PC のテストと、実機で PIE 版の答え合わせに使う
#include "jscan_cls.h"

bool jscan_fast = true;

void jscan_cls_scalar(const uint8_t *p, jscan_cls_t *out) {
    jscan_cls_t r = {0, 0, 0, 0, 0};
    for (int i = 0; i < 16; i++) {
        uint8_t c = p[i];
        uint32_t b = 1u << i;
        int op = c == '{' || c == '}' || c == '[' || c == ']' || c == ',' || c == ':';
        if (c == '"') r.q |= b;
        if (c == '\\') r.bs |= b;
        if (op) r.op |= b;
        if (op || c == '"' || c <= 0x20) r.sep |= b;
        if (c < 0x20) r.ctrl |= b;
    }
    *out = r;
}

uint32_t jscan_stop_scalar(const uint8_t *p) {
    uint32_t m = 0;
    for (int i = 0; i < 16; i++)
        if (p[i] == '"' || p[i] == '\\' || p[i] < 0x20) m |= 1u << i;
    return m;
}

uint32_t jscan_stop_scan_scalar(const uint8_t *p, uint32_t n) {
    uint32_t i = 0;
    while (i < n && !jscan_stop_scalar(p + 16 * i)) i++;
    return i;
}

#if defined(__XTENSA__)
// PIE 版が使う定数（16 バイトに揃える）。並びは jscan_pie.S と合わせる
const uint8_t jscan_pie_k[48] __attribute__((aligned(16))) = {
    // 比べた結果に掛ける重み: 2 バイトの組で 0x80 と 0x01（u16 のレーンで、下のバイトが 128、上のバイトが 256）
    0x80, 0x01, 0x80, 0x01, 0x80, 0x01, 0x80, 0x01, 0x80, 0x01, 0x80, 0x01, 0x80, 0x01, 0x80, 0x01,
    // u16 のレーン j に掛ける 4^j（リトルエンディアン）。足すと「マスク << 7」になる
    0x01, 0x00, 0x04, 0x00, 0x10, 0x00, 0x40, 0x00, 0x00, 0x01, 0x00, 0x04, 0x00, 0x10, 0x00, 0x40,
    // 16 個に並べる字: " \ 0x20 { } , : 0x80 0xA0 0xA1
    '"', '\\', 0x20, '{', '}', ',', ':', 0x80, 0xA0, 0xA1, 0, 0, 0, 0, 0, 0,
};
#endif
