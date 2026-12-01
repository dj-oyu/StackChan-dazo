# 新しい StackChan のファーム（zclaw 版、xiaozhi なし）。設計は docs/zclaw-redesign-plan.md §15、
# 状態と遷移は spec/stackchan.qnt が正。いまは QEMU（ESP32-S3）で動かして確かめる段階。
cmake_minimum_required(VERSION 3.16)
set(EXTRA_COMPONENT_DIRS ../components/sc_core ../components/sc_console)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(stackchan-next)
