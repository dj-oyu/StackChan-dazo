// 日本語フォントのデータの形。中身は ../components/jp_font の .c（lv_font_conv の出力。元のファームと共用）。
// 型の名前と並びは、その .c に合わせて LVGL 9.4（LV_FONT_FMT_TXT_LARGE=0）と同じにしてある。LVGL は使わない。
#pragma once
#include <stdint.h>

typedef enum {
    LV_FONT_FMT_TXT_CMAP_FORMAT0_FULL,
    LV_FONT_FMT_TXT_CMAP_SPARSE_FULL,
    LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY,
    LV_FONT_FMT_TXT_CMAP_SPARSE_TINY,
} lv_font_fmt_txt_cmap_type_t;

typedef struct {
    uint32_t bitmap_index : 20;
    uint32_t adv_w : 12;   // 字送り（1/16 画素）
    uint8_t box_w, box_h;
    int8_t ofs_x, ofs_y;   // ofs_y は、字の下端がベースラインからどれだけ上か
} lv_font_fmt_txt_glyph_dsc_t;

typedef struct {
    uint32_t range_start;
    uint16_t range_length;
    uint16_t glyph_id_start;
    const uint16_t *unicode_list;    // SPARSE だけ。range_start からの差を、小さい順に並べたもの
    const void *glyph_id_ofs_list;   // FULL だけ
    uint16_t list_length;
    lv_font_fmt_txt_cmap_type_t type;
} lv_font_fmt_txt_cmap_t;

typedef struct {
    const uint8_t *glyph_bitmap;   // 4 ビットの濃さ。上位 4 ビットが左の画素。行の終わりでそろえない
    const lv_font_fmt_txt_glyph_dsc_t *glyph_dsc;
    const lv_font_fmt_txt_cmap_t *cmaps;
    const void *kern_dsc;
    uint16_t kern_scale;
    uint16_t cmap_num : 9;
    uint16_t bpp : 4;
    uint16_t kern_classes : 1;
    uint16_t bitmap_format : 2;
} lv_font_fmt_txt_dsc_t;

typedef struct lv_font {
    const void *get_glyph_dsc, *get_glyph_bitmap;   // 使わない（.c が書くので残してある）
    int32_t line_height, base_line;
    uint8_t subpx;
    int8_t underline_position, underline_thickness;
    const void *dsc;                 // lv_font_fmt_txt_dsc_t
    const struct lv_font *fallback;  // ここにない字を探す次のフォント
    void *user_data;
} lv_font_t;

#ifdef __cplusplus
extern "C" {
#endif
extern const lv_font_t font_noto_jp_20_4;
#ifdef __cplusplus
}
#endif
