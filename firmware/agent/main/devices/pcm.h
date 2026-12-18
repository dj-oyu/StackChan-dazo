// マイクとスピーカーが共有する I2S0（25 kHz）の音の形の変換。ESP-IDF に依存しない（PC のテスト test/host/rt_test.cpp で試す）。
#pragma once
#include <stddef.h>
#include <stdint.h>

// 25 kHz → 16 kHz（16/25 倍）。多相の FIR（16 相 × 24 タップ、ブラックマン窓、7 kHz で切る）。表は最初の呼び出しで作る
constexpr int kPcmUp = 16, kPcmDown = 25, kPcmTaps = 24;
struct PcmDown25 {
    float h[kPcmTaps];   // 前の入力（新しいものが先）
    int phase;           // 次に出すサンプルの位置（入力の 1/16 単位で、今の入力からどれだけ先か）
};
void pcm_down25_reset(PcmDown25 &d);
// in を n 個入れて、出せた分（n * 16 / 25 前後）を out に書いて返す。out は n * 16 / 25 + 1 個入る大きさ
int pcm_down25(PcmDown25 &d, const int16_t *in, int n, int16_t *out);
