# skk_core（https://github.com/dj-oyu/cardputer-adv-pocketjs、MIT）の辞書引きだけを使う。ローマ字の入力（skk_kana.c）は使わず、
# 辞書引きが使う UTF-8 の関数だけのためにビルドする（使わない関数はリンクで外れる）。
# 元のコードは agent/skk に置く（python fetch_repos.py agent/skk）
set(s "${CMAKE_CURRENT_LIST_DIR}/../../skk/components/skk_core")
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND NOT EXISTS "${s}/skk_dict.c")
    message(FATAL_ERROR "skk がない。firmware で python fetch_repos.py agent/skk を実行する")
endif()
idf_component_register(SRCS "${s}/skk_dict.c" "${s}/skk_kana.c" INCLUDE_DIRS "${s}/include")
