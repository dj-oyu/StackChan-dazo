// 文字起こしをクラウドで（voice/cloud_stt.cpp）。CoreS3 と ESP-Mosaico
#pragma once
#include <stddef.h>
#include <stdint.h>

struct CloudSttStats {
    int status;       // HTTP の状態（届かなければ 0）
    int bytes;        // 送った音のバイト数
    int connect_ms;   // 頼みを送り始めるまで（つながっていなければ TLS の握手を含む。前もってつないでいれば錠を待つ時間だけ）
    int upload_ms;    // 音を送り終えるまで
    int server_ms;    // Space の中の時間（返事の JSON。無ければ -1）
    int total_ms;     // 全部
    bool reused;      // 前の接続（前もってつないだもの）をそのまま使った
    bool retried;     // 前の接続が切れていたので、つなぎ直した
};

// 鍵と送り先を NVS から読む。起動のタスクで 1 回呼ぶ（文字起こしのタスクはスタックが PSRAM にあり、そこから flash を読むと止まる）
void cloud_stt_load();
bool cloud_stt_ready();   // 鍵があり、ネットにつながっている
// 話し始めたときに呼ぶ。別のタスクで Space につないでおき（GET /）、聞き終わってすぐ送れるようにする。待たずに戻る
void cloud_stt_warm();
// 1 発話を送り、読みを out に書く。ctype は "application/octet-stream"（16 kHz の int16）か
// "application/x-opus-frames"（Opus のパケットを、長さ（uint16 LE）を前に付けて並べたもの）。gain_db は Space が掛ける音量（本体のマイクは小さい）
bool cloud_stt(const void *body, int bytes, const char *ctype, float gain_db, char *out, size_t cap, CloudSttStats *st);

// 送る形式を変える（試すため。コンソールの sttfmt）。kbps が 0 なら無圧縮、ほかは Opus（kbps、complexity 0〜10）
void cloud_stt_format(int kbps, int complexity);
