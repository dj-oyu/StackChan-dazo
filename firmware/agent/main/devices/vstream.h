// カメラの映像を H.264 にして、隣の画面へ流す（vstream.cpp、docs/video-stream.md）。ESP-Mosaico だけ
#pragma once
#include <stdint.h>

void vstream_set(bool on);   // 仕様の stream が変わったら、主のタスクから呼ぶ
bool devices_camera_i420(uint8_t *out, int w, int h);   // カメラの 1 枚を I420（w×h）で。なければ false（試験の絵を流す）
