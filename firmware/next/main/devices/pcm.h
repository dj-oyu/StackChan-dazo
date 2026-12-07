// マイクとスピーカーが共有する I2S0（25 kHz）の音の形の変換。ESP-IDF に依存しない（PC のテスト test/host/rt_test.cpp で試す）。
//   CoreS3 では ES7210 の MIC3 にスピーカーの音が戻らない（TDM で読んだら、返事の間も 0 前後）。エコーキャンセルの参照は、スピーカーに送った音そのもの（PcmRef）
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

// エコーキャンセルの参照。スピーカーに送った音（25 kHz）をためて、マイクの 1 フレームごとに 1 つずつ取り出す。
// 送りと受けは同じ I2S の時計で進むので、取り出す音は実際に鳴る音より DMA の分（40 ms ほど）先になる。AEC のフィルター（128 ms）に収まる。
// 空なら 0（線に流れているのも無音）。書くのはスピーカー側だけ・読むのはマイク側だけ（入りきらない新しい分は捨てる）
constexpr uint32_t kPcmRef = 1u << 12;
struct PcmRef {
    int16_t s[kPcmRef];
    volatile uint32_t head, tail;   // 書いたところ / 読んだところ（足し続けて、大きさで割って使う）
};
void pcm_ref_reset(PcmRef &r);   // 読む側が呼ぶ（前の分を捨てる）
void pcm_ref_push(PcmRef &r, const int16_t *p, int n);
int16_t pcm_ref_pop(PcmRef &r);
