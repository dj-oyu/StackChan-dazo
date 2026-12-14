# mu の測りもの（ESP32-S3 と ESP32-S31）。StackChan と同じ mu（agent/components/mu）と face3d を、
# 液晶なしで描いて、場面ごとの時間・メモリ・絵の CRC を出す。esp-emu で動かす: test/mu_suite/README.md
cmake_minimum_required(VERSION 3.22)
set(agent "${CMAKE_CURRENT_LIST_DIR}/../../agent")
set(EXTRA_COMPONENT_DIRS "${agent}/components/mu" "${agent}/components/mu_render" "${agent}/components/mu_ttf"
                         "${agent}/components/jscan" "${agent}/components/face3d" "${agent}/components/lipsync")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(mu_suite)
