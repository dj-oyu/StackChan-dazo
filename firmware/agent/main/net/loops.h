// Producer（道具 produce）。6 本のループを本体で混ぜて Opus にし、画面（Guition）のスピーカーへ流す（components/draw の draw_song_*）。
// 混ぜ方と画面の絵は components/draw/groove.h（PC で試せる）。PC の中継は要らない。
// ループは区画 loops（tools/producer/pack.py で作り、mosaico_usb_send.py flash 0xf10000=loops.bin で書く）。なければ produce を Claude に渡さない
#pragma once
#include <stdint.h>

void loops_init();    // 区画を読むタスクを始める（起動で 1 回）
bool loops_ready();   // ループがあり、曲を鳴らせる画面がつながっている
// mood（0〜3、4 は止める）・energy（1〜3）・題名（1〜12 字）にする。鳴っていなければ頭から、鳴っていれば次の小節の頭から替わる。主のタスクから呼ぶ
void loops_cue(int mood, int energy, const char *title);
// 主のタスクから呼び続ける。画面を替える時が来たら、その SVG（groove_svg）と、動きの時計の頭（曲の頭が鳴った時刻。0 は今）を返す。
// 替えなくてよければ nullptr で、origin には今の頭（揺れたら合わせ直す）
const char *loops_scene(int64_t *origin);
