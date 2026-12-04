#include "devices/marquee.h"

// 全角のカタカナ（U+30A1 ァ 〜 U+30F6 ヶ）の半角カナの番号。上の位が 1 なら濁点、2 なら半濁点を後ろに足す
static const uint16_t kKana[] = {
    0xA7, 0xB1, 0xA8, 0xB2, 0xA9, 0xB3, 0xAA, 0xB4, 0xAB, 0xB5,                          // ァアィイゥウェエォオ
    0xB6, 0x1B6, 0xB7, 0x1B7, 0xB8, 0x1B8, 0xB9, 0x1B9, 0xBA, 0x1BA,                    // カ〜ゴ
    0xBB, 0x1BB, 0xBC, 0x1BC, 0xBD, 0x1BD, 0xBE, 0x1BE, 0xBF, 0x1BF,                    // サ〜ゾ
    0xC0, 0x1C0, 0xC1, 0x1C1, 0xAF, 0xC2, 0x1C2, 0xC3, 0x1C3, 0xC4, 0x1C4,              // タ〜ド（ッ を含む）
    0xC5, 0xC6, 0xC7, 0xC8, 0xC9,                                                         // ナ〜ノ
    0xCA, 0x1CA, 0x2CA, 0xCB, 0x1CB, 0x2CB, 0xCC, 0x1CC, 0x2CC, 0xCD, 0x1CD, 0x2CD,
    0xCE, 0x1CE, 0x2CE,                                                                   // ハ〜ポ
    0xCF, 0xD0, 0xD1, 0xD2, 0xD3,                                                         // マ〜モ
    0xAC, 0xD4, 0xAD, 0xD5, 0xAE, 0xD6,                                                   // ャヤュユョヨ
    0xD7, 0xD8, 0xD9, 0xDA, 0xDB,                                                         // ラ〜ロ
    0xDC, 0xDC, 0xB2, 0xB4, 0xA6, 0xDD, 0x1B3, 0xB6, 0xB9,                                // ヮワヰヱヲンヴヵヶ
};
static_assert(sizeof kKana / sizeof kKana[0] == 0x30F6 - 0x30A1 + 1, "ァ〜ヶ");

// 1 字（符号位置）を液晶の番号にして out に書き、書いた数（0〜2）を返す
static int code(uint32_t c, uint8_t out[2]) {
    if (c >= 0xFF01 && c <= 0xFF5E) c -= 0xFEE0;                 // 全角の英数字・記号
    if (c == '\n' || c == '\t' || c == 0x3000) c = ' ';
    if (c == '~') c = '-';                                       // A00 の 0x7E は右向きの矢印
    if (c >= 0x20 && c <= 0x7D) return out[0] = (uint8_t)c, 1;
    if (c >= 0xFF61 && c <= 0xFF9F) return out[0] = (uint8_t)(c - 0xFF61 + 0xA1), 1;   // 半角カナはそのまま
    if (c >= 0x3041 && c <= 0x3096) c += 0x60;                   // ひらがな → カタカナ
    if (c >= 0x30A1 && c <= 0x30F6) {
        uint16_t k = kKana[c - 0x30A1];
        out[0] = (uint8_t)k;
        if (k >> 8 == 0) return 1;
        out[1] = k >> 8 == 1 ? 0xDE : 0xDF;
        return 2;
    }
    switch (c) {
    case 0x3002: return out[0] = 0xA1, 1;   // 。
    case 0x300C: return out[0] = 0xA2, 1;   // 「
    case 0x300D: return out[0] = 0xA3, 1;   // 」
    case 0x3001: return out[0] = 0xA4, 1;   // 、
    case 0x30FB: return out[0] = 0xA5, 1;   // ・
    case 0x30FC: return out[0] = 0xB0, 1;   // ー
    case 0x2026: return out[0] = '.', 1;    // …
    }
    return 0;
}

// UTF-8 の次の 1 字。壊れたバイトは 1 バイトずつ飛ばす（0 を返す）
static uint32_t next(const char *&p) {
    uint8_t b = (uint8_t)*p++;
    int more = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : b >= 0xC0 ? 1 : 0;
    if (b >= 0x80 && more == 0) return 0;
    uint32_t c = more ? b & (0x3F >> more) : b;
    for (int i = 0; i < more; i++, p++) {
        if (((uint8_t)*p & 0xC0) != 0x80) return 0;
        c = c << 6 | ((uint8_t)*p & 0x3F);
    }
    return c;
}

// 文を液晶の番号にしたときの字数。put なら、輪の end から書く
static uint32_t encode(Marquee &m, const char *utf8, bool put) {
    uint32_t n = 0;
    uint8_t b[2];
    for (const char *p = utf8; *p;) {
        int k = code(next(p), b);
        for (int i = 0; i < k; i++, n++) if (put) m.buf[(m.end + n) % kMarqueeBuf] = b[i];
    }
    return n;
}

bool marquee_push(Marquee &m, const char *utf8) {
    uint32_t n = encode(m, utf8, false);
    if (n == 0) return true;
    uint32_t gap = m.end == 0 ? kMarqueeCols : 2;
    if (m.end - m.pos + gap + n > kMarqueeBuf) return false;
    for (uint32_t i = 0; i < gap; i++) m.buf[m.end++ % kMarqueeBuf] = ' ';
    encode(m, utf8, true);
    m.end += n;
    return true;
}

bool marquee_step(Marquee &m, uint8_t out[kMarqueeCols]) {
    if (m.pos + kMarqueeCols >= m.end) return false;
    m.pos++;
    for (int i = 0; i < kMarqueeCols; i++) out[i] = m.buf[(m.pos + i) % kMarqueeBuf];
    return true;
}
