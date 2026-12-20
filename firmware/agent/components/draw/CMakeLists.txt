# 絵の道具（robot_draw）。SVG を中間の形（IR）に変えて、隣の画面に送る。描くのは相手（Guition。開発中は PC の agent/svg_bridge.py）。
# 変換は esp32-dual-svg-renderer（MIT）の interpreter と protocol だけを使い、renderer は入れない。
# 元のコードは agent/svg に置く（firmware で python fetch_repos.py agent/svg）。PC のテストは test/host/draw_test.cpp
set(v "${CMAKE_CURRENT_LIST_DIR}/../../svg")
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND NOT EXISTS "${v}/interpreter/interpreter.c")
    message(FATAL_ERROR "SVG の変換がない。firmware で python fetch_repos.py agent/svg を実行する")
endif()
idf_component_register(
    SRCS "drawing.cpp" "document.cpp" "pages.cpp" "palette.cpp" "source.cpp" "slides.cpp" "song.cpp" "groove.cpp" "draw.cpp" "${v}/interpreter/interpreter.c" "${v}/interpreter/svg_anim.c" "${v}/interpreter/svg_ttf_provider.c" "${v}/protocol/ir_framing.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "${v}/interpreter" "${v}/protocol"
    REQUIRES jscan
    PRIV_REQUIRES esp_driver_gpio esp_driver_uart esp_partition esp_timer)
