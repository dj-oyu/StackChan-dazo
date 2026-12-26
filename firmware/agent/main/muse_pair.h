// Muse アプリとのペアリングだけをする起動（ESP-Mosaico だけ）。内蔵 RAM がほぼ空なので、BLE は普段の起動では動かさない。
// コンソールの「muse pair」で再起動してここに入り、受け取ったデバイストークンを NVS に入れて、普段の起動に戻る
#pragma once
#include <stddef.h>
#include "sdkconfig.h"
#if CONFIG_SC_BOARD_MOSAICO
void muse_pair_request();               // ペアリングの起動で立ち上げ直す。戻らない
bool muse_pair_wanted();                // 今回の起動がそれか（読むと消える。電源を入れ直せば普段の起動）
[[noreturn]] void muse_pair_run();

// NVS に入れてある組の文字列（NVS の "muse" / "set"）
enum { MUSE_SET_NODE, MUSE_SET_ACCESS, MUSE_SET_REFRESH, MUSE_SET_USER, MUSE_SET_API, MUSE_SET_NOISE, MUSE_SET_VM, MUSE_SET_PARTS };
bool muse_set_load(const char *part[MUSE_SET_PARTS]);        // part は PSRAM に確保した中を指す（起動の間、持ち続ける）。なければ false
bool muse_set_save(const char *const part[MUSE_SET_PARTS]);  // 丸ごと入れ替える。できなければ前の組が残る。flash に書くので、スタックが内蔵 RAM のタスクから呼ぶ

// 組があれば、Muse の VM につないで命令を待つタスクを作る（muse_vm.cpp）。state は本体の様子を JSON で書く
void muse_vm_start(void (*state)(char *json, size_t n));
// コンソールの「muse clips」「muse clip <名前> [light]」「muse part <位置>」「muse drop」（agent/mosaico_usb_send.py の clips・clip が使う）。違う行なら false
bool muse_clip_command(const char *line);
#else
inline bool muse_pair_wanted() { return false; }
inline void muse_pair_run() {}
inline void muse_vm_start(void (*)(char *, size_t)) {}
#endif
