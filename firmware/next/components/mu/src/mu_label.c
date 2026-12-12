// Retained labels lay out glyphs once and draw only lines inside the clip.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "mu_priv.h"
#include "mu_internal/mu_glyph.h"

/* ---------- labels ---------- */

typedef struct {
    const mu_glyph_t *g;
    int16_t x, y;  // bitmap top left, from the label's top left
} pg_t;

typedef struct {
    char *text;
    mu_font_t font;
    uint32_t color_hex;
    mu_color_t color;
    uint32_t bg_hex;
    int8_t line_space, pad_x, pad_y, radius;
    uint8_t mode, max_lines, align;
    bool auto_h;
    // layout
    pg_t *pg;
    int npg, cap;
    uint16_t *line_first;  // first glyph of each line, nlines + 1 entries
    int nlines, text_w, layout_w, layout_h;
    uint32_t gen;
} label_t;

static bool pg_push(label_t *t, const mu_glyph_t *g, int x, int y)
{
    if (t->npg == t->cap) {
        int cap = t->cap ? t->cap * 2 : 32;
        pg_t *n = mu_realloc(t->pg, cap * sizeof(pg_t));
        if (!n) return false;
        t->pg = n;
        t->cap = cap;
    }
    t->pg[t->npg++] = (pg_t){g, (int16_t)x, (int16_t)y};
    return true;
}

static void layout(mu_obj_t *o)
{
    label_t *t = o->data;
    const int line_h = mu_font_line_h(t->font);
    int max_w = o->w - 2 * t->pad_x;
    if (t->mode == MU_CLIP || max_w <= 0) max_w = 0x7FFF;
    int step = line_h + t->line_space;
    int max_lines = t->max_lines ? t->max_lines : 0x7FFF;
    if (!t->auto_h && t->mode == MU_DOTS) {
        int fit = (o->h - 2 * t->pad_y + t->line_space) / step;
        if (fit < 1) fit = 1;
        if (fit < max_lines) max_lines = fit;
    }
    // count lines first (for line_first)
    t->npg = 0;
    t->nlines = 0;
    t->text_w = 0;
    heap_caps_free(t->line_first);
    t->line_first = NULL;
    const char *p = t->text ? t->text : "";
    int lines_cap = 16;
    t->line_first = mu_malloc(lines_cap * sizeof(uint16_t));
    const mu_glyph_t *dots = mu_glyph_get(t->font, 0x2026);
    while (t->line_first) {
        if (!*p && t->nlines > 0) break;
        const char *end, *next;
        next = mu_text_line(t->font, p, max_w, &end);
        bool last = t->nlines + 1 >= max_lines && *next;
        if (last && t->mode == MU_DOTS) {
            // cut the line so "…" fits after it
            const char *q = p;
            int x = 0;
            end = p;
            while (*q && *q != '\n') {
                const char *qn = q;
                int adv = mu_glyph_next(t->font, &qn)->adv;
                if (x + adv + dots->adv > max_w) break;
                x += adv;
                q = qn;
                end = q;
            }
            while (end > p && end[-1] == ' ') end--;
        }
        if (t->nlines + 2 > lines_cap) {
            lines_cap *= 2;
            uint16_t *n = mu_realloc(t->line_first, lines_cap * sizeof(uint16_t));
            if (!n) break;
            t->line_first = n;
        }
        t->line_first[t->nlines] = t->npg;
        int w = mu_text_width_n(t->font, p, end) + (last && t->mode == MU_DOTS ? dots->adv : 0);
        if (w > t->text_w) t->text_w = w;
        int x = t->pad_x;
        if (t->align == MU_ALIGN_CENTER) x += (o->w - 2 * t->pad_x - w) / 2;
        else if (t->align == MU_ALIGN_RIGHT) x += o->w - 2 * t->pad_x - w;
        int base = t->pad_y + t->nlines * step + mu_font_base(t->font);
        for (const char *q = p; q < end;) {
            const mu_glyph_t *g = mu_glyph_next(t->font, &q);
            if (g->w) pg_push(t, g, x + g->ox, base - g->top);
            x += g->adv;
        }
        if (last && t->mode == MU_DOTS) pg_push(t, dots, x + dots->ox, base - dots->top);
        t->nlines++;
        if (last || !*next) break;
        p = next;
    }
    if (t->line_first) t->line_first[t->nlines] = t->npg;
    t->layout_w = o->w;
    t->layout_h = t->nlines * step - t->line_space + 2 * t->pad_y;
    t->gen = mu_glyph_generation();
    if (t->auto_h) o->h = t->layout_h;
}

static void relayout(mu_obj_t *o)
{
    label_t *t = o->data;
    int old_h = o->h;
    if (t->auto_h) mu_obj_invalidate(o);
    layout(o);
    if (t->auto_h && o->h != old_h) mu_obj_invalidate(o);
    mu_obj_invalidate(o);
}

static MU_HOT void label_draw(mu_obj_t *o, const mu_dc_t *dc, const mu_area_t *a)
{
    label_t *t = o->data;
    if (t->gen != mu_glyph_generation() || t->layout_w != o->w) layout(o);
    if (!t->line_first || !t->nlines) return;
    const int line_h = mu_font_line_h(t->font);
    int step = line_h + t->line_space;
    int top = a->y1 + t->pad_y;
    // lines that can reach the clip (glyphs may stick out of their line a little)
    int first = (dc->clip.y1 - top - line_h) / step;
    int last = (dc->clip.y2 - top + line_h) / step;
    if (first < 0) first = 0;
    if (last >= t->nlines) last = t->nlines - 1;
    for (int l = first; l <= last; l++) {
        for (int i = t->line_first[l]; i < t->line_first[l + 1]; i++) {
            const pg_t *p = &t->pg[i];
            int x = a->x1 + p->x, y = a->y1 + p->y;
            if (x > dc->clip.x2 || x + p->g->w <= dc->clip.x1) continue;
            mu_mask(dc, x, y, p->g->w, p->g->h, p->g->w, p->g->a8, t->color);
        }
    }
}

static void label_bg_draw(mu_obj_t *o, const mu_dc_t *dc, const mu_area_t *a);

mu_obj_t *mu_label_create(mu_obj_t *parent, int x, int y, int w, mu_font_t f, uint32_t color_hex)
{
    mu_obj_t *o = mu_obj_create(parent, x, y, w, 0);
    if (!o) return NULL;
    label_t *t = mu_calloc(1, sizeof(*t));
    if (!t) return o;
    t->font = f;
    t->color_hex = color_hex;
    t->color = MU_RGB(color_hex);
    t->auto_h = true;
    t->mode = MU_WRAP;
    o->data = t;
    o->draw = label_draw;
    layout(o);
    return o;
}

static void label_free_layout(label_t *t)
{
    heap_caps_free(t->pg);
    heap_caps_free(t->line_first);
    t->pg = NULL;
    t->line_first = NULL;
    t->npg = t->cap = t->nlines = 0;
}

// Frees the label's own buffers (called by mu_core when the object goes).
void mu_label_free(mu_obj_t *o)
{
    if (o->draw != label_draw && o->draw != label_bg_draw) return;
    label_t *t = o->data;
    if (!t) return;
    heap_caps_free(t->text);
    label_free_layout(t);
}

void mu_label_set_text(mu_obj_t *o, const char *text)
{
    label_t *t = o->data;
    if (!t) return;
    if (t->text && strcmp(t->text, text) == 0) return;
    size_t n = strlen(text) + 1;
    char *s = mu_realloc(t->text, n);
    if (!s) return;
    memcpy(s, text, n);
    t->text = s;
    relayout(o);
}

void mu_label_set_fmt(mu_obj_t *o, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    mu_label_set_text(o, buf);
}

void mu_label_set_color(mu_obj_t *o, uint32_t hex)
{
    label_t *t = o->data;
    if (!t || t->color_hex == hex) return;
    t->color_hex = hex;
    t->color = MU_RGB(hex);
    mu_obj_invalidate(o);
}

void mu_label_set_long(mu_obj_t *o, mu_long_t mode, int max_lines)
{
    label_t *t = o->data;
    t->mode = mode;
    t->max_lines = max_lines;
    relayout(o);
}

void mu_label_set_line_space(mu_obj_t *o, int px)
{
    label_t *t = o->data;
    t->line_space = px;
    relayout(o);
}

void mu_label_set_align(mu_obj_t *o, mu_align_t a)
{
    label_t *t = o->data;
    t->align = a;
    relayout(o);
}

void mu_label_set_fixed_h(mu_obj_t *o, int h)
{
    label_t *t = o->data;
    mu_obj_invalidate(o);
    t->auto_h = false;
    o->h = h;
    relayout(o);
}

static MU_HOT void label_bg_draw(mu_obj_t *o, const mu_dc_t *dc, const mu_area_t *a)
{
    label_t *t = o->data;
    mu_rrect(dc, a, t->radius, t->bg_hex, t->bg_hex);
    label_draw(o, dc, a);
}

void mu_label_set_bg(mu_obj_t *o, uint32_t hex, int pad_x, int pad_y, int radius)
{
    label_t *t = o->data;
    t->bg_hex = hex;
    t->pad_x = pad_x;
    t->pad_y = pad_y;
    t->radius = radius;
    o->draw = label_bg_draw;
    relayout(o);
}

const char *mu_label_text(const mu_obj_t *o)
{
    const label_t *t = o->data;
    return t && t->text ? t->text : "";
}

int mu_label_text_w(const mu_obj_t *o)
{
    const label_t *t = o->data;
    return t ? t->text_w : 0;
}

void mu_label_fit(mu_obj_t *o)
{
    label_t *t = o->data;
    mu_obj_invalidate(o);
    o->w = mu_text_width(t->font, mu_label_text(o)) + 2 * t->pad_x;
    relayout(o);
}

/* ---------- debug console "fontbench" ---------- */

void mu_font_bench(mu_font_t f)
{
    static const char *text = "The quick brown fox jumps over the lazy dog 0123456789 "
                              "Microsoft published its advisory and security updates. "
                              "記事一覧最優先でパッチ続きを読む日本語の表示";
    uint32_t us[3];
    int glyphs = 0;
    for (int pass = 0; pass < 3; pass++) {
        int64_t t0 = esp_timer_get_time();
        glyphs = 0;
        for (const char *p = text; *p;) {
            mu_glyph_next(f, &p);
            glyphs++;
        }
        us[pass] = (uint32_t)(esp_timer_get_time() - t0);
    }
    printf("OK fontbench glyphs=%d pass0=%lu us pass1=%lu us pass2=%lu us\n", glyphs, (unsigned long)us[0],
           (unsigned long)us[1], (unsigned long)us[2]);
}
