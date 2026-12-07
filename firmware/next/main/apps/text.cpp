#include "apps/text.h"
#include <algorithm>
#include "ui_font.h"

static const lv_font_fmt_txt_dsc_t *dsc_of(const lv_font_t *f) { return (const lv_font_fmt_txt_dsc_t *)f->dsc; }

// 次の 1 字を取り出して進める。壊れた UTF-8 は 1 バイトずつ飛ばす（0xFFFD。フォントにないので描かれない）
static uint32_t next_char(const char *&s) {
    uint8_t c = (uint8_t)*s++;
    if (c < 0x80) return c;
    int more = c >= 0xF0 && c < 0xF8 ? 3 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xC0 && c < 0xE0 ? 1 : 0;
    if (!more) return 0xFFFD;
    uint32_t cp = c & (0x3F >> more);
    const char *p = s;
    for (int i = 0; i < more; i++, p++) {
        if (((uint8_t)*p & 0xC0) != 0x80) return 0xFFFD;
        cp = (cp << 6) | (*p & 0x3F);
    }
    s = p;
    return cp;
}

static int glyph_id(const lv_font_fmt_txt_dsc_t *d, uint32_t cp) {
    for (int i = 0; i < d->cmap_num; i++) {
        const lv_font_fmt_txt_cmap_t &m = d->cmaps[i];
        uint32_t r = cp - m.range_start;   // cp が小さければ、とても大きな数になる
        if (r >= m.range_length) continue;
        if (m.type == LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY) return m.glyph_id_start + (int)r;
        if (m.type == LV_FONT_FMT_TXT_CMAP_FORMAT0_FULL) return m.glyph_id_start + ((const uint8_t *)m.glyph_id_ofs_list)[r];
        const uint16_t *end = m.unicode_list + m.list_length, *it = std::lower_bound(m.unicode_list, end, (uint16_t)r);
        if (it == end || *it != r) continue;
        int k = (int)(it - m.unicode_list);
        return m.glyph_id_start + (m.type == LV_FONT_FMT_TXT_CMAP_SPARSE_FULL ? ((const uint16_t *)m.glyph_id_ofs_list)[k] : k);
    }
    return 0;
}

// 字の形と、それが入っているフォントのデータ。どこにもなければ nullptr
static const lv_font_fmt_txt_glyph_dsc_t *find(uint32_t cp, const lv_font_fmt_txt_dsc_t **d) {
    if (cp == ' ') {   // フォントに半角の空白がないので、幅だけの字にする（英語の語の間が詰まらないように）
        static const lv_font_fmt_txt_glyph_dsc_t space = [] { lv_font_fmt_txt_glyph_dsc_t g = {}; g.adv_w = 6 << 4; return g; }();
        *d = dsc_of(&font_noto_jp_20_4);
        return &space;
    }
    for (const lv_font_t *f = &font_noto_jp_20_4; f; f = f->fallback) {
        *d = dsc_of(f);
        if (int id = glyph_id(*d, cp)) return &(*d)->glyph_dsc[id];
    }
    return nullptr;
}
static int advance(const lv_font_fmt_txt_glyph_dsc_t *g) { return (g->adv_w + 8) >> 4; }

static uint16_t mix(uint16_t fg, uint16_t bg, int a) {   // a = 0〜15。色のバイトは、混ぜる間だけ元の順に戻す
    fg = __builtin_bswap16(fg), bg = __builtin_bswap16(bg);
    auto ch = [&](int shift, int mask) {
        int f = (fg >> shift) & mask, b = (bg >> shift) & mask;
        return (b * 15 + (f - b) * a + 7) / 15 << shift;
    };
    return __builtin_bswap16((uint16_t)(ch(11, 31) | ch(5, 63) | ch(0, 31)));
}

static int alpha(const uint8_t *bits, const lv_font_fmt_txt_glyph_dsc_t *g, int c, int r) {
    if (c >= g->box_w || r >= g->box_h) return 0;
    int n = r * g->box_w + c;
    return n & 1 ? bits[n >> 1] & 15 : bits[n >> 1] >> 4;
}

static void draw_glyph(const Band &b, int x, int y, uint16_t color, const lv_font_fmt_txt_dsc_t *d,
                       const lv_font_fmt_txt_glyph_dsc_t *g) {
    if (x >= kScreenW || x + g->box_w <= 0) return;   // 画面の外（流れる字幕の、はみ出した字）
    const uint8_t *bits = d->glyph_bitmap + g->bitmap_index;
    for (int r = std::max(0, b.y0 - y), end = std::min<int>(g->box_h, b.y0 + b.rows - y); r < end; r++) {
        uint16_t *row = b.px + (y + r - b.y0) * kScreenW;
        for (int c = 0; c < g->box_w; c++) {
            int a = alpha(bits, g, c, r), px = x + c;
            if (a && px >= 0 && px < kScreenW) row[px] = mix(color, row[px], a);
        }
    }
}

void fill_rect(const Band &b, int x, int y, int w, int h, uint16_t color) {
    int x0 = std::max(x, 0), n = std::min(x + w, kScreenW) - x0;
    for (int r = std::max(y, b.y0); n > 0 && r < std::min(y + h, b.y0 + b.rows); r++)
        std::fill_n(b.px + (r - b.y0) * kScreenW + x0, n, color);
}

int text_width(const char *s) {
    int w = 0;
    const lv_font_fmt_txt_dsc_t *d;
    while (*s)
        if (auto *g = find(next_char(s), &d)) w += advance(g);
    return w;
}

bool text_drawable(const char *s, int bytes) {
    const lv_font_fmt_txt_dsc_t *d;
    for (const char *end = s + bytes; s < end;)
        if (!find(next_char(s), &d)) return false;
    return true;
}

uint16_t text_mix(uint16_t fg, uint16_t bg, int a) { return mix(fg, bg, a); }

void text_alpha(uint8_t *out, int stride, int rows, int x, const char *s) {
    const int base = font_noto_jp_20_4.line_height - font_noto_jp_20_4.base_line;
    for (int cx = x; *s;) {
        const lv_font_fmt_txt_dsc_t *d;
        auto *g = find(next_char(s), &d);
        if (!g) continue;
        const uint8_t *bits = d->glyph_bitmap + g->bitmap_index;
        const int gx = cx + g->ofs_x, gy = base - g->box_h - g->ofs_y;
        for (int r = std::max(0, -gy); r < std::min<int>(g->box_h, rows - gy); r++)
            for (int c = std::max(0, -gx); c < std::min<int>(g->box_w, stride - gx); c++)
                out[(gy + r) * stride + gx + c] = (uint8_t)std::max<int>(out[(gy + r) * stride + gx + c], alpha(bits, g, c, r));
        cx += advance(g);
    }
}

void draw_half(const Band &b, int x, int y, uint16_t color, const char *s) {
    const lv_font_fmt_txt_dsc_t *d;
    auto *g = find(next_char(s), &d);
    if (!g) return;
    const uint8_t *bits = d->glyph_bitmap + g->bitmap_index;
    x += g->ofs_x / 2;
    y += (font_noto_jp_20_4.line_height - font_noto_jp_20_4.base_line - g->box_h - g->ofs_y) / 2;
    for (int r = std::max(0, b.y0 - y), end = std::min((g->box_h + 1) / 2, b.y0 + b.rows - y); r < end; r++)
        for (int c = 0; c < (g->box_w + 1) / 2; c++) {
            int a = alpha(bits, g, 2 * c, 2 * r) + alpha(bits, g, 2 * c + 1, 2 * r) + alpha(bits, g, 2 * c, 2 * r + 1) +
                    alpha(bits, g, 2 * c + 1, 2 * r + 1);
            uint16_t *px = b.px + (y + r - b.y0) * kScreenW + x + c;
            if (a && x + c >= 0 && x + c < kScreenW) *px = mix(color, *px, std::min(15, a * 2 / 5));   // 細い線が消えないよう、少し濃くする
        }
}

const char *text_row_end(const char *s, int w) {
    const lv_font_fmt_txt_dsc_t *d;
    for (int x = 0; *s;) {
        const char *at = s;
        uint32_t cp = next_char(s);
        if (cp == '\n') return s;
        auto *g = find(cp, &d);
        if (g && x > 0 && x + advance(g) > w) return at;
        if (g) x += advance(g);
    }
    return s;
}

void draw_text(const Band &b, int x, int y, int w, uint16_t color, const char *s, const char *end) {
    const int base = font_noto_jp_20_4.line_height - font_noto_jp_20_4.base_line;
    int cx = x;
    while (*s && s != end) {
        uint32_t cp = next_char(s);
        if (cp == '\n') { cx = x; y += kLineH; continue; }
        const lv_font_fmt_txt_dsc_t *d;
        auto *g = find(cp, &d);
        if (!g) continue;
        if (cx + advance(g) > x + w) { cx = x; y += kLineH; }
        draw_glyph(b, cx + g->ofs_x, y + base - g->box_h - g->ofs_y, color, d, g);
        cx += advance(g);
    }
}
