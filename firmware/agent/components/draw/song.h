// 曲（x-opus-frames）を画面（Guition）のスピーカーへ流す順番を決める。ESP-IDF に依存しない（PC のテスト test/host/draw_test.cpp）
//   中身は、曲の番号（u32 LE）、何バイト目から（u32 LE）、曲の一部。新しい番号の 0 バイト目が来ると、相手は前の曲をやめて替える。一部が空なら、曲の終わり。番号 0 は「止める」。
//   相手は「svgmusic <番号> <届いたバイト数> <0 待っている・1 鳴らしている・2 終わった> <鳴らした ms>」を、1 秒ごと（届いている間は 0.2 秒ごと）に送る。
//   欠けると、相手の数がそこで止まる。進まなくなったら、そこから送り直す（だから、届いたと分かるまで ring に残す）
#pragma once
#include <stddef.h>
#include <stdint.h>

constexpr uint8_t kPktMusic = 0x41;   // Guition の p4_drawing.c の PACKET_MUSIC と同じ
constexpr size_t kSongRing = 128 * 1024, kSongAhead = 64 * 1024, kSongPart = 1024, kSongHead = 8;
enum SongState { SONG_NONE, SONG_FLOWING, SONG_OVER, SONG_LOST };   // ない / 流している / 最後まで鳴った / 相手が答えないか、途中でやめた

struct Song {
    SongState state;
    uint32_t id;
    uint32_t put, sent, have, was;   // 受け取った / 送った / 相手に届いた / 前に見た have（バイト数）
    bool closed, marked;             // 全部受け取った / 終わりの印を送った
    int64_t moved, heard;            // have が最後に進んだ / 相手が最後に答えた時刻（us）
    uint8_t ring[kSongRing];
};
void song_start(Song &s, uint32_t id, int64_t now);
size_t song_put(Song &s, const uint8_t *p, size_t n);   // 入った分だけ受け取り、その数を返す
// 次に送る中身を out（kSongHead + kSongPart バイト）に書き、長さを返す。いまは送らないなら 0
size_t song_part(Song &s, int64_t now, uint8_t *out);
void song_heard(Song &s, uint32_t id, uint32_t have, int state, int64_t now);   // svgmusic の行が来た
bool song_sounding(const Song &s);   // 曲が流れている。相手が音を出し始めるより少し早い
