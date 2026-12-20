// 音楽の道具（robot_music）。曲を作る非公開の Space に頼み、届いた分から画面（Guition）のスピーカーへ流す（components/draw の draw_song_*）。
// 鍵は NVS "sc" の music_key（なければ stt_key）、頼む先は music_url（Space の POST /music の URL）。agent/provision.ps1 で書く。どちらもコードにもログにも出さない
#pragma once
#include <stddef.h>
#include "jscan.h"

enum MusicResult { MUSIC_OK, MUSIC_BAD, MUSIC_WAIT };   // 進んだ / できなかった / まだ分からない（input を nullptr にして、また呼ぶ）
bool music_ready();   // 鍵と頼む先があり、曲を鳴らせる画面がつながっている
// input は robot_music の引数（zc_json.c の MUSIC_SCHEMA）。OK と BAD のときは、why に Claude に返す文を書く。主のタスクから呼ぶ
// 曲ができるのは 30 秒から 1 分半ほどあとなので、断られたかどうかだけを数秒見て戻る。待つ間も呼ぶ側を止めない
MusicResult music_call(const js_val *input, char *why, size_t n);
// 戻ったあとで曲ができなかったら、1 回だけ、その訳（話す文）。なければ nullptr
const char *music_trouble();
void music_quiet();   // 作りかけ・届きかけの曲をやめる（Producer のループに替えるとき）。画面への送り出しは、相手の曲が替わって止まる
