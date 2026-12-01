// jp_font の .c が include する "lvgl.h" の代わり。フォントのデータを読むのに要るものだけ
#pragma once
#include <stddef.h>
#include "ui_font.h"

#define LVGL_VERSION_MAJOR 9
#define LVGL_VERSION_MINOR 4
#define LV_VERSION_CHECK(x, y, z) ((x) < 9 || ((x) == 9 && (y) <= 4))
#define LV_ATTRIBUTE_LARGE_CONST
#define LV_FONT_SUBPX_NONE 0
#define lv_font_get_glyph_dsc_fmt_txt NULL
#define lv_font_get_bitmap_fmt_txt NULL
