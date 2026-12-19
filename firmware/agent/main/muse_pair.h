// Muse アプリとのペアリングだけをする起動（ESP-Mosaico だけ）。内蔵 RAM がほぼ空なので、BLE は普段の起動では動かさない。
// コンソールの「muse pair」で再起動してここに入り、受け取ったデバイストークンを NVS に入れて、普段の起動に戻る
#pragma once
#include "sdkconfig.h"
#if CONFIG_SC_BOARD_MOSAICO
void muse_pair_request();               // ペアリングの起動で立ち上げ直す。戻らない
bool muse_pair_wanted();                // 今回の起動がそれか（読むと消える。電源を入れ直せば普段の起動）
[[noreturn]] void muse_pair_run();
#else
inline bool muse_pair_wanted() { return false; }
inline void muse_pair_run() {}
#endif
