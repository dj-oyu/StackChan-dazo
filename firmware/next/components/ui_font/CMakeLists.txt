# 日本語フォントのデータ。元のファームと同じ ../components/jp_font の .c を、LVGL なしでコンパイルする。
# 作り方とライセンスは jp_font の CMakeLists.txt と LICENSE にある
set(jp "${CMAKE_CURRENT_LIST_DIR}/../../../components/jp_font")
idf_component_register(
    SRCS "${jp}/font_noto_jp_20_4.c" "${jp}/font_noto_jp_20_4_extra.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "compat"
)
target_compile_definitions(${COMPONENT_LIB} PRIVATE LV_LVGL_H_INCLUDE_SIMPLE)
