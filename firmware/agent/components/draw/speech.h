// 文を画面（Guition）に話させる順番を決める。ESP-IDF に依存しない（PC のテスト test/host/draw_test.cpp）
//   中身は、文の番号（u32 LE）、声（u8）、高さ（i8、半音）、速さ（u8、%）、0、文（UTF-8）。番号 0 は「全部やめる」。同じ番号をもう一度送っても、2 度は話さない。
//   相手は「svgspeech <最後に受け取った文の番号> <1 話している・2 話し終えた> <途切れた回数>」を、受け取ったとき、話し終えたとき、1 秒ごとに送る。
//   文は 1 つずつ送る（相手が答えるのは最後の番号だけなので、2 つ送ると、どこまで話したか分からない）
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "draw.h"

constexpr uint8_t kPktSpeech = 0x44;   // Guition の p4_drawing.c の PACKET_SPEECH と同じ
constexpr size_t kSpeechHead = 8;
constexpr uint8_t kSpeechVoice = 1, kSpeechSpeed = 100;   // mio、ふつうの高さと速さ（ユーザーが聞いて選んだ）

struct Speech {
    DrawSpeech state;
    uint32_t id, hush;        // 話させている文 / やめさせた文（0 はない）
    int64_t asked, sent, heard, taken;   // 頼んだ / 最後に送った / 相手が最後に答えた / 受け取ったと答えた時刻（us）
    bool hush_now;            // やめさせるのを、まだ送っていない
};
void speech_start(Speech &s, uint32_t id, int64_t now);
void speech_stop(Speech &s);
enum SpeechSend { SPEECH_SEND_NONE, SPEECH_SEND_TEXT, SPEECH_SEND_STOP };
SpeechSend speech_step(Speech &s, int64_t now);   // 状態を進め、いま送るものを返す。待っている間、くり返し呼ぶ
void speech_heard(Speech &s, uint32_t id, int state, int64_t now);   // svgspeech の行が来た
size_t speech_part(uint32_t id, const char *text, size_t n, uint8_t *out, size_t cap);   // 送る中身を書き、長さを返す。入らなければ 0
