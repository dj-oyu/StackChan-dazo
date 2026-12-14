// 日本語の字を、画面の帯（RGB565）に描く（§15.1 apps/）。字は mu の TrueType（区画 font の agent/font/jp_sans.ttf）で、液晶の画素のまま描く
#pragma once
#include <stdint.h>
#if __has_include("sdkconfig.h")
#include "sdkconfig.h"
#endif

static constexpr int kScreenW = 320, kScreenH = 240;   // 2D の画面の座標の大きさ（どの板でも同じ）
static constexpr int kLineH = 26;   // 1 行の高さ（字は 20 px）

// 液晶の大きさと、2D の画面を液晶に置く倍率（kUiNum / kUiDen）と上の余白。
// CoreS3 は液晶そのまま。ESP-Mosaico（480×480）は 1.5 倍に広げ、上下に 60 行ずつ余る（画面の上下の端に接する塗りは、余りまで伸ばす）
#if defined(CONFIG_SC_BOARD_MOSAICO) && CONFIG_SC_BOARD_MOSAICO
static constexpr int kPanelW = 480, kPanelH = 480, kUiNum = 3, kUiDen = 2, kUiTop = 60;
#else
static constexpr int kPanelW = 320, kPanelH = 240, kUiNum = 1, kUiDen = 1, kUiTop = 0;
#endif
static constexpr bool kUiScaled = kUiNum != kUiDen;
static_assert(kScreenW * kUiNum / kUiDen == kPanelW && 2 * kUiTop + kScreenH * kUiNum / kUiDen == kPanelH, "2D の画面は液晶の幅いっぱい");
constexpr int ui_fdiv(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }   // 負の数も下へ丸める割り算
constexpr int panel_x(int x) { return ui_fdiv(x * kUiNum, kUiDen); }   // 2D の画面の座標 → 液晶の座標
constexpr int panel_y(int y) { return kUiTop + ui_fdiv(y * kUiNum, kUiDen); }
// 液晶の座標 → 2D の画面の座標（タッチ）。画面の外は端にする
constexpr int screen_x(int px) { return px < 0 ? 0 : px >= kPanelW ? kScreenW - 1 : ui_fdiv(px * kUiDen, kUiNum); }
constexpr int screen_y(int py) {
    return py < kUiTop ? 0 : py >= kPanelH - kUiTop ? kScreenH - 1 : ui_fdiv((py - kUiTop) * kUiDen, kUiNum);
}

// 液晶の帯（幅 kPanelW、上から py0 行目からの prows 行）。y0・rows は、帯にかかる 2D の画面の行（端の行も含むよう広めに）。
// 描く側は 2D の画面の座標で描き、y0・rows で帯にかからない物を飛ばす。画素に触るのは text.cpp（と panel_blend）だけ
struct Band {
    uint16_t *px;
    int y0, rows;
    int py0, prows;
};
inline Band band_at(uint16_t *px, int py, int prows) {
    const int y0 = ui_fdiv((py - kUiTop) * kUiDen, kUiNum), y1 = -ui_fdiv(-(py + prows - kUiTop) * kUiDen, kUiNum);
    return {px, y0, y1 - y0, py, prows};
}
static constexpr int kLineHP = kLineH * kUiNum / kUiDen;   // 液晶での 1 行の高さ

// 帯の画素は mu と同じく、この CPU の並びの RGB565（液晶へ送るときに mu が入れ替える）
constexpr uint16_t rgb565(uint32_t rgb) { return (uint16_t)(((rgb >> 8) & 0xF800) | ((rgb >> 5) & 0x07E0) | ((rgb >> 3) & 0x001F)); }
bool text_init();   // 区画 font のフォントを mu に渡す（mu の鍵を持って）。なければ字は出ない
// 画面の外にはみ出した分は描かない
void fill_rect(const Band &b, int x, int y, int w, int h, uint16_t color);
int text_width(const char *utf8);   // 1 行の幅
bool text_drawable(const char *utf8, int bytes);   // どの字もフォントにあるか
// (x, y) を左上にして描く。改行の字か、幅 w を超える所で（mu の禁則で）改行する。end があれば、その手前まで
void draw_text(const Band &b, int x, int y, int w, uint16_t color, const char *utf8, const char *end = nullptr);
const char *text_row_end(const char *utf8, int w);   // draw_text と同じ決まりで改行したときの、次の行の先頭
// 1 行の字の濃さ（0〜15）を、液晶の画素で、幅 stride・高さ rows（kLineHP）のバイトの絵に描く（(x, 0) を左上に。はみ出した分は描かない）。
// 毎回描き直す字幕は、一度この絵にしてから panel_blend で重ねる（縁の分も含めて毎回描くと遅い）
void text_alpha(uint8_t *out, int stride, int rows, int x, const char *utf8);
uint16_t text_mix(uint16_t fg, uint16_t bg, int a);   // 帯の画素 bg に、色 fg を濃さ a（0〜15）で重ねる
// 液晶の (px, py) を左上にした w × h の濃さの絵 a(c, r)（0〜15）を、色 color で帯に重ねる
template <class A> void panel_blend(const Band &b, int px, int py, int w, int h, uint16_t color, A a) {
    for (int r = b.py0 > py ? b.py0 - py : 0, re = b.py0 + b.prows - py < h ? b.py0 + b.prows - py : h; r < re; r++) {
        uint16_t *row = b.px + (py + r - b.py0) * kPanelW;
        for (int c = px < 0 ? -px : 0, ce = kPanelW - px < w ? kPanelW - px : w; c < ce; c++)
            if (int v = a(c, r)) row[px + c] = text_mix(color, row[px + c], v);
    }
}
// 1 字を、縦横半分の大きさで描く（高さ kLineH / 2、幅 text_width() / 2）
void draw_half(const Band &b, int x, int y, uint16_t color, const char *utf8);
