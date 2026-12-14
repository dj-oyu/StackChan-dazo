#pragma once

// Shared with the retained label implementation. Glyphs belong to the
// renderer and are invalidated when its cache generation changes.
#include "mu_render.h"

struct mu_glyph {
    mu_glyph_t *next;
    uint32_t key;  // font << 24 | codepoint
    uint8_t w, h, adv;
    int8_t ox, top;
    uint8_t a8[];
};

uint32_t mu_glyph_generation(void);
const mu_glyph_t *mu_glyph_get(mu_font_t font, uint32_t cp);
const mu_glyph_t *mu_glyph_next(mu_font_t font, const char **s);
int mu_text_width_n(mu_font_t font, const char *s, const char *end);
