#include "palette.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// 5 色は、色の見え方が違う人にも見分けやすいよう、明るさも変えてある。どれも bg と panel の上で読める。1 つだけ変えるときは、全部を見比べ直す
#define VIOLET "#9B6BFF"
#define SAKURA "#FFB7D5"
#define SKY "#3FA9E0"
#define MINT "#9CF5AE"
#define CORAL "#FF6A55"
#define AMBER "#F0B030"   // 注意の色。どのパレットでも同じ
// 名前は見分けるためだけのもの。Claude には実際の色の値を渡す（zc_json.c の PALETTE_TABLE。draw_test が、ここと同じかを確かめる）
static const Palette PALETTES[] = {
    {"violet", "#1B1030", "#281947", "#36225F", "#4C3879", {"#4B2BA8", "#B04A86"}, SAKURA, {VIOLET, SAKURA, SKY, MINT, CORAL}},
    {"teal", "#0C1E2E", "#122C3E", "#1A3E54", "#2F6175", {"#14508C", "#1C7A70"}, MINT, {SKY, MINT, VIOLET, SAKURA, CORAL}},
    {"maroon", "#2A1018", "#3A1722", "#552533", "#7D3C48", {"#8C2A4C", "#B8502E"}, SAKURA, {CORAL, SAKURA, SKY, MINT, VIOLET}},
    {"plum", "#250E2B", "#351640", "#4C2459", "#70407A", {"#5A1F78", "#A83A6A"}, SAKURA, {SAKURA, VIOLET, SKY, MINT, CORAL}},
    {"navy", "#0F1834", "#182448", "#253768", "#3D5288", {"#1C2F7A", "#5E2F96"}, SAKURA, {VIOLET, SKY, SAKURA, CORAL, MINT}},
};

const Palette &palette_of(js_val input) {
    const js_val name = js_get(input, "palette");
    for (const Palette &p : PALETTES) if (js_type(name) == JS_STR && js_str_eq(name, p.name)) return p;
    return PALETTES[0];
}

const char *tag_end(const char *tag) {
    for (char quote = 0; *tag; tag++)
        if (quote) { if (*tag == quote) quote = 0; }
        else if (*tag == '"' || *tag == '\'') quote = *tag;
        else if (*tag == '>') return tag;
    return nullptr;
}

bool view_box(const char *tag, float v[4]) {
    const char *box = strstr(tag, "viewBox"), *end = tag_end(tag);
    if (!box || !end || box > end || !(box = strpbrk(box, "\"'")) || box > end) return false;
    for (int i = 0; i < 4; i++) {
        char *stop;
        box += strspn(box, "\"', ");
        v[i] = strtof(box, &stop);
        if (stop == box) return false;
        box = stop;
    }
    return v[2] > 0 && v[3] > 0;
}

static const char *color(const char *name, size_t n, const Palette &p) {   // var(--名前) の本当の色。書いた文より長くならない
    if (n == 2 && name[0] == 'c' && name[1] >= '1' && name[1] < '1' + kTones) return p.tone[name[1] - '1'];
    const struct { const char *name, *color; } ROLE[] = {
        {"bg", p.bg}, {"panel", p.panel}, {"head", p.head}, {"line", p.line}, {"warn", AMBER}, {"ink", "#F8F2FC"},
        {"dim", "#D2C6E4"}, {"faint", "#A99CC4"}, {"fade", "url(#fade)"}, {"deep", "url(#deep)"}, {"glow", p.glow},
    };
    for (const auto &r : ROLE) if (strlen(r.name) == n && memcmp(r.name, name, n) == 0) return r.color;
    return "#F8F2FC";
}

bool paint(char *svg, size_t cap, const Palette &p) {
    char *o = svg;
    bool in = false;   // タグの中。外の文字は、そのまま
    for (const char *s = svg; *s;) {
        if (*s == '<' || *s == '>') in = *s == '<';
        const char *end = in && strncmp(s, "var(--", 6) == 0 ? strchr(s, ')') : nullptr;
        if (!end) { *o++ = *s++; continue; }
        const char *c = color(s + 6, strcspn(s + 6, " ,)"), p);   // var(--c1, red) の代わりの色は使わない
        while (*c) *o++ = *c++;
        s = end + 1;
    }
    *o = '\0';
    char *const tag = strstr(svg, "<svg"), *at = tag ? (char *)tag_end(tag) : nullptr;
    if (!at || at[-1] == '/') return true;   // 読めない SVG は、あとで変換が断る
    float v[4] = {0, 0, 800, 480};
    if (!view_box(tag, v)) v[0] = v[1] = 0, v[2] = 800, v[3] = 480;
    static const char *const NO[kTones] = {"", "1", "2", "3", "4"};   // fade、fade1、…。Claude が url(#fade) と書いても出る
    char add[kPaint];
    int n = snprintf(add, sizeof add, "<defs><linearGradient id=\"deep\" y2=\"1\"><stop stop-color=\"%s\"/><stop offset=\"1\" stop-color=\"%s\"/></linearGradient>", p.deep[0], p.deep[1]);
    for (int i = 0; i < kTones; i++)
        n += snprintf(add + n, sizeof add - n, "<linearGradient id=\"fade%s\"><stop stop-color=\"%s\"/><stop offset=\"1\" stop-color=\"%s\"/></linearGradient>", NO[i], p.tone[i], (i ^ 1) < kTones ? p.tone[i ^ 1] : AMBER);
    n += snprintf(add + n, sizeof add - n, "</defs><rect x=\"%g\" y=\"%g\" width=\"%g\" height=\"%g\" fill=\"%s\"/>", v[0] - v[2], v[1] - v[3], 3 * v[2], 3 * v[3], p.bg);   // 縦横の比が画面と違っても、端まで塗る
    if ((size_t)(o - svg) + n >= cap) return false;
    at++;
    memmove(at + n, at, (size_t)(o - at) + 1);
    memcpy(at, add, (size_t)n);
    return true;
}
