// 日本語の字を、画面の帯（幅 320、RGB565）に描く（§15.1 apps/）
#pragma once
#include <stdint.h>
#if __has_include("sdkconfig.h")
#include "sdkconfig.h"
#endif

static constexpr int kScreenW = 320, kScreenH = 240;   // 2D の画面の座標の大きさ（どの板でも同じ）
static constexpr int kLineH = 26;   // font_noto_jp_20_4 の行の高さ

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
// 描く側は 2D の画面の座標で描き、y0・rows で帯にかからない物を飛ばす。画素に触るのは text.cpp（と text_blend）だけ
struct Band {
    uint16_t *px;
    int y0, rows;
    int py0, prows;
};
inline Band band_at(uint16_t *px, int py, int prows) {
    const int y0 = ui_fdiv((py - kUiTop) * kUiDen, kUiNum), y1 = -ui_fdiv(-(py + prows - kUiTop) * kUiDen, kUiNum);
    return {px, y0, y1 - y0, py, prows};
}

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
// 2D の画面の (x, y) を左上にした w × h の濃さの絵 a(c, r)（0〜15）を、色 color で帯に重ねる。
// 倍率が 1 でなければ、液晶の画素ごとに、絵を双線形に引いて濃さを決める
template <class A> void text_blend(const Band &b, int x, int y, int w, int h, uint16_t color, A a) {
    auto at = [&](int c, int r) -> int { return (unsigned)c < (unsigned)w && (unsigned)r < (unsigned)h ? a(c, r) : 0; };
    if (!kUiScaled) {
        for (int r = b.y0 - y > 0 ? b.y0 - y : 0, end = b.y0 + b.rows - y < h ? b.y0 + b.rows - y : h; r < end; r++) {
            uint16_t *row = b.px + (y + r - b.y0) * kPanelW;
            for (int c = x < 0 ? -x : 0, ce = kPanelW - x < w ? kPanelW - x : w; c < ce; c++)
                if (int v = at(c, r)) row[x + c] = text_mix(color, row[x + c], v);
        }
        return;
    }
    int x0 = panel_x(x) - 1, x1 = panel_x(x + w) + 1, y0 = panel_y(y) - 1, y1 = panel_y(y + h) + 1;   // 双線形のにじみの分、1 画素広く
    x0 = x0 < 0 ? 0 : x0, x1 = x1 > kPanelW ? kPanelW : x1;
    y0 = y0 < b.py0 ? b.py0 : y0, y1 = y1 > b.py0 + b.prows ? b.py0 + b.prows : y1;
    for (int py = y0; py < y1; py++) {
        // 液晶の画素の中心の、絵の中での位置（1/256 画素。絵の画素の中心を整数に）
        const int v = ui_fdiv((2 * (py - kUiTop) + 1) * kUiDen * 128, kUiNum) - y * 256 - 128, r = v >> 8, fy = v & 255;
        uint16_t *row = b.px + (py - b.py0) * kPanelW;
        for (int px = x0; px < x1; px++) {
            const int u = ui_fdiv((2 * px + 1) * kUiDen * 128, kUiNum) - x * 256 - 128, c = u >> 8, fx = u & 255;
            const int s = (at(c, r) * (256 - fx) + at(c + 1, r) * fx) * (256 - fy) + (at(c, r + 1) * (256 - fx) + at(c + 1, r + 1) * fx) * fy;
            if (s >= 32768) row[px] = text_mix(color, row[px], (s + 32768) >> 16);
        }
    }
}
// 1 字を、縦横半分の大きさで描く（高さ kLineH / 2、幅 text_width() / 2）
void draw_half(const Band &b, int x, int y, uint16_t color, const char *utf8);
