// 考え中の背景（電脳空間の文字の雨）。face3d の中だけで使う
#pragma once
#include "face3d.h"

static constexpr int kRainPitch = 6;   // 1 字は 5x5 の点と 1 点の空き
static constexpr int kRainCols = kFaceW / kRainPitch, kRainRows = kFaceH / kRainPitch;

extern bool g_rain_on;                  // 雨か暗い背景が見えている（false なら、背景は今までと同じ）
void rain_reset();
void rain_update(float think, bool hood, float dt);   // 1 秒に kRainSteps 回だけ動かす
uint16_t rain_bg(uint16_t c);           // 背景の色を暗くする
void rain_row(int y, uint16_t *row);    // 背景の上に、y 行目の字を塗る
void rain_changed(int *y0, int *y1);    // 前に聞いてから雨の見え方が変わりうる行を、描き直す行 [*y0, *y1) に足す

// 字の形（5x5 の点。ビット y * 5 + x）と色（PC の見本にも使う）
uint32_t rain_mask(const struct jsg &g);
uint16_t rain_color(int cls, int level);   // level は 1〜4（4 は列の先頭）
