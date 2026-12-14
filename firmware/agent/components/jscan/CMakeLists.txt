# cJSON に代わる、確保をしない JSON の読み書き（docs/jscan-spec.md）。
set(srcs "jscan.c" "jscan_cls.c" "jsample.c")   # jsample: 文字の雨（face3d）に流す字を、文から飛び飛びに読む
if(IDF_TARGET STREQUAL "esp32s3")
    list(APPEND srcs "jscan_pie.S" "jscan_probe.c")
endif()
idf_component_register(SRCS ${srcs} INCLUDE_DIRS "include")
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
