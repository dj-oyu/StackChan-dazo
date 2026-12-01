// 日本語の字を、画面の帯（幅 320、RGB565）に描く（§15.1 apps/）
#pragma once
#include <stdint.h>

static constexpr int kScreenW = 320, kScreenH = 240;
static constexpr int kLineH = 26;   // font_noto_jp_20_4 の行の高さ

// 画面のうち、上から y0 行目からの rows 行
struct Band {
    uint16_t *px;
    int y0, rows;
};

constexpr uint16_t rgb565(uint32_t rgb) {
    return (uint16_t)(((rgb >> 8) & 0xF800) | ((rgb >> 5) & 0x07E0) | ((rgb >> 3) & 0x001F));
}
void fill_rect(const Band &b, int x, int y, int w, int h, uint16_t color);
int text_width(const char *utf8);   // 1 行の幅
// (x, y) を左上にして描く。\n か、幅 w を超える所で改行する
void draw_text(const Band &b, int x, int y, int w, uint16_t color, const char *utf8);
