#pragma once

// Caller-owned RGB565 buffers. No panel or engine task is required.
// Serialize font access (including measurement and drawing) across tasks.
// In the full UI, use the engine task or hold mu_lock().
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_attr.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MU_HOT IRAM_ATTR  // code that runs per pixel / per glyph / per object drawn

/* ---------- geometry and colour ---------- */

typedef struct {
    int16_t x1, y1, x2, y2;  // inclusive
} mu_area_t;

typedef uint16_t mu_color_t;  // RGB565
#define MU_RGB(hex) ((mu_color_t)((((hex) >> 8) & 0xF800) | (((hex) >> 5) & 0x07E0) | (((hex) >> 3) & 0x001F)))

static inline int mu_w(const mu_area_t *a) { return a->x2 - a->x1 + 1; }
static inline int mu_h(const mu_area_t *a) { return a->y2 - a->y1 + 1; }
static inline bool mu_intersect(mu_area_t *out, const mu_area_t *a, const mu_area_t *b)
{
    out->x1 = a->x1 > b->x1 ? a->x1 : b->x1;
    out->y1 = a->y1 > b->y1 ? a->y1 : b->y1;
    out->x2 = a->x2 < b->x2 ? a->x2 : b->x2;
    out->y2 = a->y2 < b->y2 ? a->y2 : b->y2;
    return out->x1 <= out->x2 && out->y1 <= out->y2;
}
static inline bool mu_contains(const mu_area_t *outer, const mu_area_t *in)
{
    return in->x1 >= outer->x1 && in->y1 >= outer->y1 && in->x2 <= outer->x2 && in->y2 <= outer->y2;
}
static inline bool mu_has_point(const mu_area_t *a, int x, int y)
{
    return x >= a->x1 && x <= a->x2 && y >= a->y1 && y <= a->y2;
}
static inline mu_area_t mu_rect(int x, int y, int w, int h)
{
    mu_area_t a = {(int16_t)x, (int16_t)y, (int16_t)(x + w - 1), (int16_t)(y + h - 1)};
    return a;
}

/* ---------- drawing (mu_draw.c) ---------- */

// A surface or strip in screen coordinates. Clip must be inside buf_area.
typedef struct {
    uint16_t *buf;    // pixel (buf_area.x1, buf_area.y1); stride = width of buf_area
    mu_area_t buf_area;
    mu_area_t clip;   // draw only here (inside buf_area)
} mu_dc_t;

enum { MU_SIDE_TOP = 1, MU_SIDE_BOTTOM = 2, MU_SIDE_LEFT = 4, MU_SIDE_RIGHT = 8, MU_SIDE_ALL = 15 };

void mu_fill(const mu_dc_t *dc, const mu_area_t *a, mu_color_t c);
void mu_fill_opa(const mu_dc_t *dc, const mu_area_t *a, mu_color_t c, uint8_t opa);
void mu_fill_vgrad(const mu_dc_t *dc, const mu_area_t *a, uint32_t top_hex, uint32_t bottom_hex);
void mu_fill_hgrad(const mu_dc_t *dc, const mu_area_t *a, uint32_t left_hex, uint32_t right_hex);
void mu_border(const mu_dc_t *dc, const mu_area_t *a, int width, mu_color_t c, int sides);
void mu_hline(const mu_dc_t *dc, int x1, int x2, int y, mu_color_t c);
void mu_vline(const mu_dc_t *dc, int x, int y1, int y2, mu_color_t c);
// Rounded rectangle (anti-aliased corners), solid or with a vertical gradient.
void mu_rrect(const mu_dc_t *dc, const mu_area_t *a, int radius, uint32_t top_hex, uint32_t bottom_hex);
// Ring of a rounded rectangle: width pixels inside a.
void mu_rrect_border(const mu_dc_t *dc, const mu_area_t *a, int radius, int width, mu_color_t c);
// 8-bit alpha mask (w x h, row stride) at x, y in colour c.
void mu_mask(const mu_dc_t *dc, int x, int y, int w, int h, int stride, const uint8_t *mask, mu_color_t c);
// Filled triangle (no anti-aliasing: small pixel-art arrows).
void mu_triangle(const mu_dc_t *dc, int x0, int y0, int x1, int y1, int x2, int y2, mu_color_t c);

/* ---------- fonts and text (mu_text.c) ---------- */

#define MU_MAX_FONTS 16

typedef uint8_t mu_font_t;  // from mu_font_add

typedef struct mu_glyph mu_glyph_t;

// Adds a font: TrueType data (kept, not copied: it must stay) drawn px pixels
// high. Fonts made from the same data share it.
// Labels cut short with MU_DOTS end in U+2026 …: a font used that way needs
// it. A code point the font lacks draws as the font's "missing" box.
esp_err_t mu_font_add(const uint8_t *ttf, size_t size, int px, mu_font_t *out);

// An 8-bit alpha bitmap drawn instead of the font's glyph for cp (icons in
// the private use area, say). Of the icons for one cp, the one whose size is
// closest to the font's px is used.
typedef struct {
    uint32_t cp;           // codepoint
    uint8_t size;          // font size it goes with
    uint8_t adv, w, h;
    int8_t ox;             // bitmap left from the pen
    int8_t top;            // bitmap top above the baseline
    const uint8_t *a8;
} mu_icon_t;
// icons: ended by an entry with cp 0; kept, not copied. NULL for none.
void mu_font_set_icons(const mu_icon_t *icons);

int mu_font_line_h(mu_font_t f);
int mu_font_base(mu_font_t f);  // baseline below the line top
// Spelling used by the P4 renderer.
static inline int mu_font_baseline(mu_font_t f) { return mu_font_base(f); }
bool mu_font_has(mu_font_t f, uint32_t cp);  // the font (or an icon) has cp
int mu_text_width(mu_font_t f, const char *s);
// Number of UTF-8 bytes fitting max_w pixels, without word wrapping.
// The byte limit may fall inside a character. Stops before it or at NUL.
size_t mu_text_fit(mu_font_t f, const char *s, size_t bytes, int max_w);
// One line of text with its line top at y (no wrapping; for buttons and keys).
void mu_draw_text(const mu_dc_t *dc, int x, int y, mu_font_t f, mu_color_t c, const char *s);
// Draw complete characters in [s, end). NULL end means a NUL-terminated string.
void mu_draw_text_n(const mu_dc_t *dc, int x, int y, mu_font_t f, mu_color_t c, const char *s, const char *end);
// Wraps s as a label does (at max_w px, at a newline, with the kinsoku rules):
// the first line is [s, *end) and the next starts at the returned pointer.
const char *mu_text_line(mu_font_t f, const char *s, int max_w, const char **end);
// The coverage (0-255) of one line, line top at y, into an 8-bit picture
// (stride x rows), keeping the larger value. Returns the pen x after it.
int mu_text_alpha(mu_font_t f, const char *s, uint8_t *out, int stride, int rows, int x, int y);

void mu_font_stats(uint32_t *glyphs, uint32_t *bytes, uint32_t *misses);

#ifdef __cplusplus
}
#endif
