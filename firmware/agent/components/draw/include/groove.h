// Producer の音と絵（PC の bridge.py と scene.mjs を本体に移したもの）。ESP-IDF に依存しない（PC のテスト test/host/draw_test.cpp）
//   音: 6 本のループ（ドラム D1・D2、ベース B1・B2、鍵盤 K1・K2。48 kHz モノラル、8 秒 = 120 BPM の 4 小節）を、mood と energy で決まる重みで足す。
//   20 ms（960 サンプル）ずつ作り、重みの替わり目は次の小節の頭（2 秒 = 100 フレーム）で、その 20 ms だけ前の重みから滑らかに移す。
//   絵: 題名・mood の色・16 拍の目盛り・MIX の段。拍の動きは SVG のアニメーション（8 秒でくり返す）にして、曲の頭に合わせて送る（draw_groove）
#pragma once
#include <stddef.h>
#include <stdint.h>

constexpr int kLoops = 6, kLoopFrame = 960, kLoopFrames = 400, kBarFrames = 100;
constexpr int kGrooveSongFrames = 16400;   // 1 曲（相手の置き場 4 MB に入る 328 秒）。ここで曲を終え、次の曲として頭から続ける
constexpr int kGrooveStop = 4;             // mood の stop

void groove_weights(int mood, int energy, float w[kLoops]);   // stop なら全部 0

struct Groove {
    int idx;                    // 次に作るフレーム（曲の頭から）
    float w[kLoops];            // 今の重み
    int mood, energy;           // 今の mood と energy
    int next_mood, next_energy, at;   // at が 0 以上なら、そのフレームから替える
};
void groove_start(Groove &g, int mood, int energy);
// 次の小節の頭から替える。そのフレームを返す（今がちょうど頭なら、今）
int groove_cue(Groove &g, int mood, int energy);
// 次のフレームを out に作る。loop[k] は、ループ k の (idx % kLoopFrames) 番目の 960 サンプル
void groove_frame(Groove &g, const int16_t *const loop[kLoops], int16_t out[kLoopFrame]);

// 画面の SVG を out に書く（属性は ' で囲み、" と \ は使わないので、そのまま JSON の文字列に入る）。長さを返す。入らなければ 0
// title は 1〜12 字の UTF-8（producer.h の Setlist で確かめたもの）
size_t groove_svg(int mood, int energy, const char *title, char *out, size_t n);
