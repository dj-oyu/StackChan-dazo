// 絵・スライド・文書の色。Claude はパレットの名前を選び、SVG の中では var(--c1) のような役目の名前で書く。本当の色と背景は、ここで当てはめる。ESP-IDF に依存しない（PC のテスト test/host/draw_test.cpp）
#pragma once
#include <stddef.h>
#include "jscan.h"

constexpr int kTones = 5;
struct Palette {
    const char *name;                          // zc_json.c の PALETTE_SCHEMA と同じ
    const char *bg, *panel, *head, *line;      // 背景 / 面 / 濃いめの面 / 面の枠
    const char *deep[2], *glow;                // 白い字を載せる面のグラデーション / その上で目立つ字
    const char *tone[kTones];                  // c1 と c2 が主役。fade と文書の章の線は、隣の色（1 と 2、3 と 4、5 と注意の色）へのグラデーション
};
const Palette &palette_of(js_val input);       // input の palette。なければ初めのもの
const char *tag_end(const char *tag);          // <svg などのタグを閉じる > の所。なければ nullptr
bool view_box(const char *tag, float v[4]);    // <svg の viewBox
// svg（cap バイトの場所）の役目の名前を本当の色に替え、背景とグラデーションの定義を足す。場所が足りなければ false
bool paint(char *svg, size_t cap, const Palette &p);
constexpr size_t kPaint = 1200;                // paint が足す長さは、これより短い
