// 口パクの時間の動き。形は mouth.h の表と、face3d の共通の変形に任せて、ここは「いつ、どの音の口か」だけを決める。
// ESP-IDF に依存しない（PC のテスト test/host/lips_test.cpp）
//   読み上げ: 合成が使う音素の番号と長さから、音と同じ刻み（256 サンプル = 11.6 ms）の口の並びを先に作る（lips_track）
//   Realtime: 音しか届かないので、声の大きさに合わせて、日本語の拍らしい口を乱数で並べる（lips_babble）
#pragma once
#include <stdint.h>
#include "mouth.h"

struct LipFrame { int8_t v[6]; };   // FaceMouth を -100..100 で詰めたもの
LipFrame lips_pack(const FaceMouth &m);
FaceMouth lips_unpack(const LipFrame &f);

// ids[0..n) は sanoTTS-jp の音素の番号（token_table.h）、frames はその長さ。out に書いた数を返す（cap を超えたら 0）
int lips_track(const int32_t *ids, const int32_t *frames, int n, LipFrame *out, int cap);

// 口の開きを、声の大きさに合わせる。loud は、その声の山に対する今の大きさ 0..1。開きの大半は音量が決め、幅・丸さ・歯・舌は音の形のまま。
// 読み上げ 23 文で、開口部の大きさと音量の相関は、形だけで開くと 0.5、こうすると 0.8 近く（聞こえる強弱に口がついてくる）
void lips_loud(FaceMouth &m, float loud);
float lips_peak(float peak, float level, float dt);   // その声の山（最近の最大。ゆっくり下がる）を進める

// 2 つの口の、見た目の違い（0 で同じ。口の開き 1 つ分で 1）
float lips_distance(const FaceMouth &a, const FaceMouth &b);

struct Babble {
    uint32_t rng = 1;
    float peak = 0.2f;        // 最近の声の大きさの山。声ごとの大きさの違いを合わせる
    float low = 1;            // この拍に入ってからの、声の谷
    float t = 0, len = 0;     // 今の拍に入ってからの秒数と、長さの上限
    float hush = 1;           // 声が途切れてからの秒数
    int shape = MOUTH_REST, onset = MOUTH_REST;   // 今の拍の母音と、その頭の子音の口
    FaceMouth now = {};
};
FaceMouth lips_babble(Babble &b, float level, float dt);   // level は今の声の大きさ 0..1。毎回呼ぶ
