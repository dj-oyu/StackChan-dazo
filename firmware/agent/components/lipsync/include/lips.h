// 口パク: 音から、口の形（mouth.h の 6 つの数）を決める。描き方は使う側に任せる。画面に見える時刻との合わせは lip_aim.h。
// ESP-IDF に依存しない（PC のテスト test/host/lips_test.cpp）
//   音素の分かる声（読み上げ）: 音素の番号と長さから口の並びを作り（lips_track）、音と一緒にためて（lip_tape_put）、見える間に鳴る所の口を取り出す（lip_tape_pick）
//   音しかない声（Realtime）: 声の大きさに合わせて、日本語の拍らしい口を乱数で並べる（lips_babble）
#pragma once
#include <stdint.h>
#include "mouth.h"

struct LipFrame { int8_t v[6]; };   // FaceMouth を -100..100 で詰めたもの
LipFrame lips_pack(const FaceMouth &m);
FaceMouth lips_unpack(const LipFrame &f);

// 音素の番号ごとの口。合成のエンジンごとに 1 つ作る。番号は first から count 個で、はじめの vowels 個が母音、次の weak 個が声にならない母音、
// 残りが子音（ん・っ も）。ほかの番号は、区切りや印として扱う。子音は、次の母音の口から shape へ mix だけ寄せる
struct LipPhone { uint8_t shape; float mix; };
struct LipPhones { const LipPhone *phone; int first, count, vowels, weak; };
extern const LipPhones kSanoTtsPhones;   // sanoTTS-jp（lips_sanotts.cpp）

// ids[0..n) は set の音素の番号、frames はその長さ。out に書いた数を返す（cap を超えたら 0）
int lips_track(const LipPhones &set, const int32_t *ids, const int32_t *frames, int n, LipFrame *out, int cap);

// 口の開きを、声の大きさに合わせる。loud は、その声の山に対する今の大きさ 0..1。開きの大半は音量が決め、幅・丸さ・歯・舌は音の形のまま。
// 読み上げ 23 文で、開口部の大きさと音量の相関は、形だけで開くと 0.5、こうすると 0.8 近く（聞こえる強弱に口がついてくる）
void lips_loud(FaceMouth &m, float loud);
float lips_peak(float peak, float level, float dt);   // その声の山（最近の最大。ゆっくり下がる）を進める

// 2 つの口の、見た目の違い（0 で同じ。口の開き 1 つ分で 1）
float lips_distance(const FaceMouth &a, const FaceMouth &b);

// 鳴る音と同じ刻みの、口の記録。音の輪と同じ番号（起動からのサンプル数。2^32 で一周してよい）で書いて読む。
// ring は frames 個の置き場で、使う側が用意する（hop × frames は 2 の累乗）
struct LipTape {
    LipFrame *ring;
    uint32_t frames;
    int hop, rate;            // 1 つの口が受け持つサンプル数と、1 秒のサンプル数
    float peak = 0.2f;        // 声の山
};
// at 番のサンプルから hop 個分の口を書く。shape は lips_track の 1 つ（開きは level 0..1 で決め直す）。分からなければ nullptr
void lip_tape_put(LipTape &t, uint32_t at, const LipFrame *shape, float level);
// start 番から鳴り始めた音の、from〜until 番目のサンプルの口のうち、*m（今見えている口）といちばん違うものを *m に入れる。
// 1 枚が見えている間に口が閉じて開くと、真ん中の形だけを見せたのでは拍が抜けて見えるため。end から先は、まだ音がない（表情の口に戻る）。
// 形の分からない所があれば false（声の大きさで動かす）
bool lip_tape_pick(const LipTape &t, uint32_t start, int64_t from, int64_t until, int64_t end, FaceMouth *m);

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
