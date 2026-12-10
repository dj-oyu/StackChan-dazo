#include "apps/text.h"
#include <algorithm>
#include <string.h>
#include "esp_log.h"
#include "esp_partition.h"
#include "mu.h"

// 字の大きさ（液晶の画素）と、行の上から字の並ぶ線まで（2D の画面の座標。今までのフォントと同じ位置）
static constexpr int kPx = 20 * kUiNum / kUiDen, kBase = 20;
static mu_font_t s_font, s_half;
static bool s_ok;

bool text_init() {
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "font");
    const void *ttf;
    esp_partition_mmap_handle_t handle;
    s_ok = p && esp_partition_mmap(p, 0, p->size, ESP_PARTITION_MMAP_DATA, &ttf, &handle) == ESP_OK &&
           mu_font_add((const uint8_t *)ttf, p->size, kPx, &s_font) == ESP_OK &&
           mu_font_add((const uint8_t *)ttf, p->size, kPx / 2, &s_half) == ESP_OK;
    if (!s_ok) ESP_LOGE("text", "区画 font にフォントがない（idf.py flash で書く）。字は出ない");
    return s_ok;
}

// 次の 1 字を取り出して進める。壊れた UTF-8 は 1 バイトずつ飛ばす（0xFFFD。フォントにない）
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

static int to_panel(int w) { return w * kUiNum / kUiDen; }
static int to_screen(int pw) { return (pw * kUiDen + kUiNum - 1) / kUiNum; }
static int line_top(mu_font_t f, int y, int base) { return panel_y(y) + to_panel(base) - mu_font_base(f); }   // mu の行の上（液晶）
static mu_dc_t dc_of(const Band &b) {
    const mu_area_t a = {0, (int16_t)b.py0, kPanelW - 1, (int16_t)(b.py0 + b.prows - 1)};
    return {b.px, a, a};
}

// 画面の上下の端に接する塗りは、液晶の端まで伸ばす（倍率が 1 でない液晶の、上下の余り）
void fill_rect(const Band &b, int x, int y, int w, int h, uint16_t color) {
    const int x0 = std::max(panel_x(x), 0), n = std::min(panel_x(x + w), kPanelW) - x0;
    const int y0 = std::max(y <= 0 ? 0 : panel_y(y), b.py0), y1 = std::min(y + h >= kScreenH ? kPanelH : panel_y(y + h), b.py0 + b.prows);
    for (int r = y0; n > 0 && r < y1; r++) std::fill_n(b.px + (r - b.py0) * kPanelW + x0, n, color);
}

int text_width(const char *s) { return s_ok ? to_screen(mu_text_width(s_font, s)) : 0; }

bool text_drawable(const char *s, int bytes) {
    for (const char *end = s + bytes; s_ok && s < end;)
        if (!mu_font_has(s_font, next_char(s))) return false;
    return true;
}

uint16_t text_mix(uint16_t fg, uint16_t bg, int a) {   // a = 0〜15
    auto ch = [&](int shift, int mask) {
        int f = (fg >> shift) & mask, b = (bg >> shift) & mask;
        return (b * 15 + (f - b) * a + 7) / 15 << shift;
    };
    return (uint16_t)(ch(11, 31) | ch(5, 63) | ch(0, 31));
}

void text_alpha(uint8_t *out, int stride, int rows, int x, const char *s) {
    if (!s_ok) return;
    mu_text_alpha(s_font, s, out, stride, rows, x, to_panel(kBase) - mu_font_base(s_font));
    for (int i = 0; i < stride * rows; i++) out[i] = (uint8_t)((out[i] * 15 + 127) / 255);
}

void draw_half(const Band &b, int x, int y, uint16_t color, const char *s) {
    if (!s_ok || !*s) return;
    const char *e = s;
    next_char(e);
    const mu_dc_t dc = dc_of(b);
    mu_draw_text_n(&dc, panel_x(x), line_top(s_half, y, kBase / 2), s_half, color, s, e);
}

const char *text_row_end(const char *s, int w) {
    const char *end;
    if (s_ok) return mu_text_line(s_font, s, to_panel(w), &end);
    end = strchr(s, '\n');
    return end ? end + 1 : s + strlen(s);
}

void draw_text(const Band &b, int x, int y, int w, uint16_t color, const char *s, const char *end) {
    if (!s_ok) return;
    const mu_dc_t dc = dc_of(b);
    for (; *s && (!end || s < end); y += kLineH) {
        const char *e, *next = mu_text_line(s_font, s, to_panel(w), &e);
        if (y < b.y0 + b.rows && y + kLineH > b.y0)   // 帯にかかる行だけ
            mu_draw_text_n(&dc, panel_x(x), line_top(s_font, y, kBase), s_font, color, s, end && end < e ? end : e);
        s = next;
    }
}
