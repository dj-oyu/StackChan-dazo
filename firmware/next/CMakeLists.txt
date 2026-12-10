# 新しい StackChan のファーム（zclaw 版、xiaozhi なし）。設計は docs/zclaw-redesign-plan.md §15、
# 状態と遷移は spec/stackchan.qnt が正。いまは QEMU（ESP32-S3）で動かして確かめる段階。
cmake_minimum_required(VERSION 3.16)
# 画面を描く mu（python fetch_repos.py next/mu で取ってきて、patches/mu.patch を当てる）
set(EXTRA_COMPONENT_DIRS ../components/sc_core ../components/sc_console mu/components/mu mu/components/mu_ttf)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# 板ごとに依存の lock を分ける（CoreS3 は ESP-IDF 6.0.1、ESP-Mosaico は 6.2 で作り、1 つの lock だと互いに書き換えて
# 6.1 以上でだけ入る espressif/esp_sccb_intf が esp-video-components の esp_sccb_intf とぶつかった）
idf_build_set_property(DEPENDENCIES_LOCK dependencies.lock.${IDF_TARGET})
project(stackchan-next)
