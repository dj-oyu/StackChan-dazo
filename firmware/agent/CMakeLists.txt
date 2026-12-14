# 新しい StackChan のファーム（zclaw 版、xiaozhi なし）。設計は docs/zclaw-redesign-plan.md §15、
# 状態と遷移は spec/stackchan.qnt が正。いまは QEMU（ESP32-S3）で動かして確かめる段階。
cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS ../components/sc_core ../components/sc_console)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# 板ごとに依存の lock を分ける（CoreS3 は ESP-IDF 6.0.1、ESP-Mosaico は 6.2 で作り、1 つの lock だと互いに書き換えて
# 6.1 以上でだけ入る espressif/esp_sccb_intf が esp-video-components の esp_sccb_intf とぶつかった）
idf_build_set_property(DEPENDENCIES_LOCK dependencies.lock.${IDF_TARGET})
# 1 枚の絵で動かせる量。描く側（Guition）の SVG_RENDER_MAX_PATH_NODES は、NODES 以上にする
idf_build_set_property(COMPILE_DEFINITIONS "-DSVG_ANIM_MAX_NODES=64u" "-DSVG_ANIM_MAX_TRACKS=96u" APPEND)
project(stackchan-agent)
