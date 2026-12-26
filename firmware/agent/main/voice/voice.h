// マイク・スピーカー、WakeNet、Realtime、TTS、文字起こし（§15.1 voice/）。WakeNet は、まだ空の実装
#pragma once
#include <stddef.h>
#include "mouth.h"

void voice_wakenet(bool on);
// Realtime の声の会話（OpenAI Realtime API、G.711 μ-law 8 kHz。実機だけ。voice/realtime.cpp）。仕様の Talk の間だけつける。
// voice_realtime(false) は、マイクとつなぎ口を返し終えてから戻る。起きたことは voice_rt_event が古い順に 1 つ返す（なければ VRT_NONE）
void voice_realtime(bool on);
enum VoiceRt { VRT_NONE, VRT_CONNECTED, VRT_FAILED, VRT_RESPONDING, VRT_DONE, VRT_DROPPED, VRT_QUIET, VRT_BARGED };
// つながった / つなげなかった / 返事を始めた / 返事を鳴らし終えた / 切れた / 30 秒話しかけられない / 返事の途中で話しかけられた
int voice_rt_event();
void voice_rt_barge();   // 返事の途中のタッチ: 返事を取り消して聞き直す
float voice_rt_level();  // 返事の声の大きさ（0〜1）
void voice_tts(bool on);
// 文字起こし（Ralomi。実機だけ。voice/stt.cpp）。voice_stt(true) で聞き始め、話し終わるか 5 秒黙っていたら止まる。
// voice_stt(false) は、マイクと作業領域を返し終えてから戻る
void voice_stt(bool on);
void voice_listen_init();   // モデルを開く。起動のタスクで、voice_init のあとに呼ぶ（区画を mmap するので）
// 聞き終わっていれば、聞き取ったかな（UTF-8）を out に入れて 1、何も聞き取れなかったら 0。聞いている間と、聞いていないときは -1
int voice_heard(char *out, size_t cap);
#if CONFIG_SC_BOARD_MOSAICO
// 試し（シリアルの stt mic / stt pcm <n>）。マイクで 1 回聞くか、PC から USB で 16 kHz の音（int16）を n サンプル受け取って文字にし、
// 「stt: かな | …」を出す（agent/mosaico_usb_send.py）
void voice_stt_test(const char *arg);
#endif
int voice_listen_stage();   // 聞いている間の段。0: 声を待っている、1: 声が来ている、2: 黙り始めて文字にしている（ui.h の UiListen と同じ並び）
// 読み上げ（sanoTTS-jp。実機だけ）。text（UTF-8、長さは問わない）を PSRAM に写して、読み上げを待つ列に積む。積めなければ false。
// 喋るのは仕様が tts を立てたとき（voice_tts(true)。積んだ順に 1 つ）。鳴り終わるまで voice_busy() が true
void voice_init();   // 起動の最初に呼ぶ（合成の作業領域を内蔵 RAM に取っておく）
bool voice_ready();   // 読み上げの準備がそろった
void voice_body(bool on);   // true なら、文を話せる画面がつながっていても、いつも本体の声で話す
bool voice_push(const char *text);
bool voice_busy();
// いま鳴っている声の大きさ（0〜1。喋っていなければ 0）。口の開き具合に使う
float voice_level();
// いま鳴っている音より from〜to 秒先の口の形のうち、*m（今見えている口）といちばん違うもの（合成に使った音素と長さから。lips.h）。
// 1 枚が見えている間に口が閉じて開くと、真ん中の形だけを見せたのでは拍が抜けて見えるため。喋っていないか、形が分からなければ false
bool voice_lips(float from, float to, FaceMouth *m);
// 字幕: 今の声より少し（0.5 秒）先の、原文の文を out に入れ、その文のどこまで来たか（0..1）を frac に入れる。
// 喋っていなければ false（out は空）
bool voice_caption(char *out, size_t cap, float *frac);
// スライドの話す文（caption.h の印がある）を喋っていれば、その資料の番号と、今が何ページ目か
bool voice_page(int *deck, int *page);
