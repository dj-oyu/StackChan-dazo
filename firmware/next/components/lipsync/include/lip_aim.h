// 口パクと画面の時刻合わせ。口の形を決めてから目に見えるまでの遅れを測り、見える間に鳴る音の区間を返す。時刻は全部 us。
// ESP-IDF に依存しない。1 つのロックの中で呼ぶ
#pragma once
#include <stdint.h>

struct LipAim {
    float lead = 0.04f;          // 口を、音よりこれだけ先に動かす（秒）。人の口も声より先に動き、遅れて見えるほうが目立つ（実機で 0・40・80 ms を見比べて決めた）
    int64_t sound_us = 0;        // 音が、その時計より遅れて出る分
    int64_t lag_us[2] = {20000, 40000};   // 形を決めてから見えるまで（ならしたもの）。[0] 口だけを描く 1 枚、[1] 全部を描く 1 枚
    int64_t hold_us = 35000;     // 1 枚の口が見えている長さ（ならしたもの）
    int64_t posed_at = 0;        // 今の 1 枚の形を決めた時刻
    float aimed = 0;             // 今の 1 枚が狙う、そこから先の秒数
    bool full = false;
    int64_t from = 0, last = 0, gap = 0, meant = 0;   // 話している間の記録（LipReport）
    float off = 0, worst = 0;
    int n = 0;
};

// now に形を決める 1 枚が見えている間に鳴る音は、今鳴っている音の from〜until 秒先
struct LipWindow { float from, until; };
LipWindow lip_aim(LipAim &a, int64_t now, bool full);

// 話し終わりまでの、口の速さと音とのずれ（前の 1 枚が見えていた間の真ん中で比べる。正なら口が遅い）
struct LipReport { float fps, off_ms, worst_ms; int gap_ms; };
// その 1 枚の口が seen に見えた。talking は、まだ話している間か。話し終わったら 1 回だけ true を返し、*r に入れる
bool lip_seen(LipAim &a, int64_t seen, bool talking, LipReport *r);
