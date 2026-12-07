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

// 帯の画素は、液晶へ送る順（上位バイトが先）で持つ。送る前の入れ替えが要らない
constexpr uint16_t rgb565(uint32_t rgb) {
    return (uint16_t)(((rgb >> 16) & 0x00F8) | ((rgb >> 13) & 0x0007) | ((rgb << 3) & 0xE000) | ((rgb << 5) & 0x1F00));
}
// 画面の外にはみ出した分は描かない
void fill_rect(const Band &b, int x, int y, int w, int h, uint16_t color);
int text_width(const char *utf8);   // 1 行の幅
bool text_drawable(const char *utf8, int bytes);   // どの字もフォントにあるか
// (x, y) を左上にして描く。\n か、幅 w を超える所で改行する。end があれば、その手前まで
void draw_text(const Band &b, int x, int y, int w, uint16_t color, const char *utf8, const char *end = nullptr);
const char *text_row_end(const char *utf8, int w);   // draw_text と同じ決まりで改行したときの、次の行の先頭
// 1 行の字の濃さ（0〜15）を、幅 stride・高さ rows のバイトの絵に描く（(x, 0) を左上に。はみ出した分は描かない）。
// 毎回描き直す字幕は、一度この絵にしてから text_mix で重ねる（フォントはフラッシュにあり、読み上げの合成と取り合うと遅い）
void text_alpha(uint8_t *out, int stride, int rows, int x, const char *utf8);
uint16_t text_mix(uint16_t fg, uint16_t bg, int a);   // 帯の画素 bg に、色 fg を濃さ a（0〜15）で重ねる
// 1 字を、縦横半分の大きさで描く（高さ kLineH / 2、幅 text_width() / 2）
void draw_half(const Band &b, int x, int y, uint16_t color, const char *utf8);
