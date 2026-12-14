# 実機のクロックで face3d を測る（ESP32-S3 = CoreS3、ESP32-S31 = ESP-Mosaico）。命令ごとの遅れの表と、描いている間の
# 命令ごとの時間（タイマーの割り込みで、そのとき実行していた命令の番地を集める）を出す。使い方: README.md
cmake_minimum_required(VERSION 3.22)
set(next "${CMAKE_CURRENT_LIST_DIR}/../../next")
set(EXTRA_COMPONENT_DIRS "${next}/components/face3d" "${next}/components/lipsync" "${next}/components/jscan")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(clock)
