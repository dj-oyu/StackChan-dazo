// カメラの映像を H.264 にして、隣の画面へ流す（vstream.cpp、docs/video-stream.md）。ESP-Mosaico だけ
#pragma once
#include <stdint.h>

void vstream_set(bool on);   // 仕様の stream が変わったら、主のタスクから呼ぶ
bool devices_camera_yuyv(uint8_t *out, int w, int h);   // カメラの 1 枚を Y0 U Y1 V（w×h）で。撮れなければ false（試験の絵を流す）。out が null なら、そのために始めたカメラを止める（mosaico_camera.cpp）
