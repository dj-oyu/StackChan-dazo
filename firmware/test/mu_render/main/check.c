// Render directly into application memory. No mu_init, LCD, or touch driver.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mu_render.h"

extern const uint8_t font_start[] asm("_binary_jp_sans_ttf_start");
extern const uint8_t font_end[] asm("_binary_jp_sans_ttf_end");

enum { W = 83, H = 37, PAD = 5, STRIDE = W + PAD, GUARD = 0xa55a };
static uint16_t reference[H][W], tile[H][STRIDE];
static mu_font_t font;

static void check(bool ok, int line)
{
    if (!ok) {
        printf("render check failed at line %d\n", line);
        abort();
    }
}
#define CHECK(expr) check((expr), __LINE__)

static void scene(const mu_dc_t *dc)
{
    mu_area_t full = mu_rect(0, 0, W, H), box = mu_rect(4, 3, W - 8, H - 6);
    mu_fill_vgrad(dc, &full, 0x191a22, 0x405377);
    mu_rrect(dc, &box, 6, 0x174050, 0x243866);
    mu_fill_opa(dc, &box, MU_RGB(0x202010), 48);
    mu_draw_text(dc, 6, 8, font, MU_RGB(0xffffff), "候補 Aあ");
}

static void compare(int rows, int inset)
{
    for (int y = 0; y < H; y += rows) {
        int h = H - y < rows ? H - y : rows;
        for (int j = 0; j < H; ++j)
            for (int x = 0; x < STRIDE; ++x) tile[j][x] = GUARD;
        // A non-zero origin and a stride larger than the visible rectangle.
        mu_dc_t dc = {&tile[0][0], mu_rect(inset, y, STRIDE, h), mu_rect(inset, y, W - 2 * inset, h)};
        scene(&dc);
        for (int j = 0; j < H; ++j) {
            for (int x = 0; x < STRIDE; ++x) {
                bool visible = j < h && x < W - 2 * inset;
                CHECK(tile[j][x] == (visible ? reference[y + j][x + inset] : GUARD));
            }
        }
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(mu_font_add(font_start, font_end - font_start, 16, &font));
    CHECK(mu_font_has(font, 0x3042));
    CHECK(mu_font_baseline(font) == mu_font_base(font));
    const char *s = "AあB";
    int w = mu_text_width(font, "Aあ");
    CHECK(mu_text_fit(font, s, strlen(s), w) == 4);
    CHECK(mu_text_fit(font, s, 3, w) == 1);
    CHECK(mu_text_fit(font, s, strlen(s), 0) == 0);
    const char single[] = {'A'};
    CHECK(mu_text_fit(font, single, sizeof(single), w) == 1);
    mu_area_t full = mu_rect(0, 0, W, H);
    mu_dc_t dc = {&reference[0][0], full, full};
    const char partial[] = {(char)0xe3, (char)0x81};
    CHECK(mu_text_fit(font, partial, sizeof(partial), w) == 0);
    mu_draw_text_n(&dc, 0, 0, font, 0xffff, partial, partial + sizeof(partial));
    CHECK(memcmp(reference, tile, sizeof(reference)) == 0);
    scene(&dc);
    compare(8, 0);
    compare(10, 0);
    compare(15, 0);
    compare(13, 11);
    puts("MU_RENDER_OK");
}
