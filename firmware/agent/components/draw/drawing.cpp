#include "drawing.h"
#include "source.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ir_framing.h"

static constexpr float kPlain = 0.007f, kPlainMost = 0.16f;   // 字の形で許すずれ。字の大きさに対する割合と、上限

void swap_signs(char *s) {   // 画面のフォントにない記号を、形の近い字に替える（長くならない）
    static const struct { const char *from, *to; } SIGNS[] = {{"−", "-"}, {"–", "-"}, {"—", "-"}, {"•", "・"}, {"～", "〜"}, {"≤", "≦"}, {"≥", "≧"}};
    char *o = s;
    while (*s) {
        const char *to = nullptr;
        for (const auto &x : SIGNS) if (strncmp(s, x.from, 3) == 0) to = x.to;
        if (!to) { *o++ = *s++; continue; }
        s += 3;
        while (*to) *o++ = *to++;
    }
    *o = '\0';
}

// 字の形を、画面で見分けられない範囲で簡単にしてから渡す。線が減るので、1 枚に入る字が増え、送るのも描くのも速くなる
struct Plain {
    const svg_glyph_sink_t *to;
    void *ctx;
    float slack, x, y;                 // 許すずれ / 渡し終えた点
    enum { NONE, EDGE, CURVE } held;   // まだ渡していない線
    float kx, ky, ex, ey, off;         // その曲がり方と終わり / まとめたときのずれの合計
};
static bool let_go(Plain &p) {
    const auto held = p.held;
    p.held = Plain::NONE, p.off = 0;
    if (held == Plain::NONE) return true;
    p.x = p.ex, p.y = p.ey;
    return held == Plain::EDGE ? p.to->line_to(p.ctx, p.ex, p.ey) : p.to->quad_to(p.ctx, p.kx, p.ky, p.ex, p.ey);
}
static float off_line(float px, float py, float ax, float ay, float bx, float by) {   // 点 p と線分 ab の離れ
    const float dx = bx - ax, dy = by - ay, d2 = dx * dx + dy * dy;
    float t = d2 > 0 ? ((px - ax) * dx + (py - ay) * dy) / d2 : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return hypotf(px - ax - t * dx, py - ay - t * dy);
}
static bool plain_move(void *c, float x, float y) {
    Plain &p = *(Plain *)c;
    return let_go(p) && (p.x = x, p.y = y, p.to->move_to(p.ctx, x, y));
}
static bool plain_line(void *c, float x, float y) {
    Plain &p = *(Plain *)c;
    if (p.held == Plain::EDGE) {   // 前の線と、ほぼまっすぐにつながる
        const float off = off_line(p.ex, p.ey, p.x, p.y, x, y);
        if (p.off + off < p.slack) return p.ex = x, p.ey = y, p.off += off, true;
    }
    if (!let_go(p)) return false;
    return p.held = Plain::EDGE, p.ex = x, p.ey = y, true;
}
static bool plain_quad(void *c, float kx, float ky, float x, float y) {
    Plain &p = *(Plain *)c;
    const float sx = p.held ? p.ex : p.x, sy = p.held ? p.ey : p.y;
    if (off_line(kx, ky, sx, sy, x, y) / 2 < p.slack * 0.7f) return plain_line(c, x, y);   // ほぼまっすぐ
    if (p.held == Plain::CURVE) {   // 続く 2 つの曲線を 1 つにする。曲がり方は、両端の向きが交わる所
        const float ax = p.kx - p.x, ay = p.ky - p.y, bx = x - kx, by = y - ky, cross = ax * by - ay * bx;
        if (fabsf(cross) > 1e-6f) {
            const float u = ((x - p.x) * by - (y - p.y) * bx) / cross, v = ((x - p.x) * ay - (y - p.y) * ax) / cross;   // 初めの点から前へ u、終わりの点から後ろへ v
            if (u > 0 && v > 0) {
                const float mx = p.x + u * ax, my = p.y + u * ay;
                float off = 1e9f, ox = p.x, oy = p.y;
                for (int i = 1; i <= 8; i++) {
                    const float t = i / 8.f, a = (1 - t) * (1 - t), b = 2 * t * (1 - t), nx = a * p.x + b * mx + t * t * x, ny = a * p.y + b * my + t * t * y;
                    off = fminf(off, off_line(p.ex, p.ey, ox, oy, nx, ny));
                    ox = nx, oy = ny;
                }
                if (p.off + off < p.slack) return p.kx = mx, p.ky = my, p.ex = x, p.ey = y, p.off += off, true;
            }
        }
    }
    if (!let_go(p)) return false;
    return p.held = Plain::CURVE, p.kx = kx, p.ky = ky, p.ex = x, p.ey = y, true;
}
static bool plain_cubic(void *c, float a, float b, float d, float e, float x, float y) {
    Plain &p = *(Plain *)c;
    return let_go(p) && (p.x = x, p.y = y, p.to->cubic_to(p.ctx, a, b, d, e, x, y));
}
static bool plain_close(void *c) {
    Plain &p = *(Plain *)c;
    return let_go(p) && p.to->close_path(p.ctx);
}
bool plain_glyph(uint32_t c, float size, const svg_glyph_sink_t *sink, void *ctx, float *advance, void *font) {
    static const svg_glyph_sink_t PLAIN = {plain_move, plain_line, plain_quad, plain_cubic, plain_close};
    Plain p = {sink, ctx, fminf(size * kPlain, kPlainMost), 0, 0, Plain::NONE, 0, 0, 0, 0, 0};
    return svg_ttf_glyph_provider(c, size, sink ? &PLAIN : nullptr, &p, advance, font);
}

bool drawing_svg(Drawing &d, char *text, const Palette &p, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *why, size_t n) {
    swap_signs(text);
    if (!paint(text, kSvgMax, p)) return snprintf(why, n, "svg が長すぎる。もっと簡単な絵にする。"), false;
    svg_interpreter_init(&d.svg, ir, ir_cap);
    svg_interpreter_set_anim_timeline(&d.svg, &d.motion);
    if (font) svg_interpreter_set_glyph_provider(&d.svg, plain_glyph, font);
    if (strstr(text, "<svg") && svg_interpreter_compile_svg(&d.svg, text, strlen(text))) return true;
    return snprintf(why, n, d.svg.last_error == SVG_ERR_IR_OVERFLOW ? "絵が複雑すぎる。文字か図形を減らす。" : "svg を読めない。"), false;
}

// 右端の高さの中央に、もう一度話す印（くるっと巻いた矢印）を重ねる。隅は、相手の画面のホームボタンと重なる。長さは kAgain より短い
constexpr size_t kAgain = 480;
static void add_again(char *svg) {
    char *const tag = strstr(svg, "<svg"), *end = nullptr;
    for (char *q = svg; (q = strstr(q, "</svg>")); q++) end = q;
    if (!tag || !end) return;
    float v[4];
    if (!view_box(tag, v)) v[0] = v[1] = 0, v[2] = 800, v[3] = 480;
    const float u = fminf(v[2] / 800, v[3] / 480);
    snprintf(end, kSvgMax - (size_t)(end - svg),
             "<g transform=\"translate(%g %g) scale(%g)\"><circle r=\"34\" fill=\"var(--head)\" stroke=\"var(--ink)\" stroke-width=\"2\"/>"
             "<path d=\"M2 -15A15 15 0 1 1 -15 0\" fill=\"none\" stroke=\"var(--ink)\" stroke-width=\"4\" stroke-linecap=\"round\"/>"
             "<path d=\"M2 -25V-5L-11 -15Z\" fill=\"var(--ink)\"/></g></svg>", v[0] + v[2] - 48 * u, v[1] + v[3] / 2, u);
}

// 書いたとおりに出ない所を言う。黙って出ないと、描いた側は気づけない
static void drawing_notes(const Drawing &d, const char *text, char *why, size_t n) {
    static const char *const LOST[] = {"<pattern", "<textPath", "<image", "<foreignObject", "@keyframes", "transform-box", "mix-blend-mode", "paint-order", "vector-effect", "writing-mode",
                                       "<feMorphology", "<feConvolveMatrix", "<feDiffuseLighting", "<feSpecularLighting", "<feImage", "<feTile", "<feFuncR", "<feFuncG", "<feFuncB",
                                       "hueRotate", "hue-rotate", "saturate", "grayscale", "brightness"};
    size_t at = 0;
    for (const char *w : LOST) if (strstr(text, w) && at < n) at += (size_t)snprintf(why + at, n - at, at ? "、%s" : "効いていないもの: %s", w + (*w == '<' || *w == ' '));
    if (at && at < n) at += (size_t)snprintf(why + at, n - at, "。");
    const unsigned lost = (unsigned)(d.motion.dropped_nodes + d.motion.dropped_tracks + d.motion.dropped_keys);
    if (lost && at < n) snprintf(why + at, n - at, "動かないアニメーションが %u 個ある（動く部品は %u、動きは %u、1 つの動きの値は %u まで）。", lost, SVG_ANIM_MAX_NODES, SVG_ANIM_MAX_TRACKS, SVG_ANIM_MAX_KEYS);
}

static bool read_picture(Drawing &d, js_val input, const Palette &p, bool again, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *text, char *why, size_t n) {
    why[0] = '\0';
    const int32_t len = js_str(js_get(input, "svg"), text, kSvgMax);
    if (len <= 0) return snprintf(why, n, "svg がない。"), false;
    if ((size_t)len >= kSvgMax) return snprintf(why, n, "svg が長すぎる。もっと簡単な絵にする。"), false;
    if (again && (size_t)len + kAgain < kSvgMax) add_again(text);
    if (!drawing_svg(d, text, p, font, ir, ir_cap, why, n)) return false;
    if (!font && strstr(text, "<text")) snprintf(why, n, "text の文字は出ていない。");
    else drawing_notes(d, text, why, n);
    return true;
}

bool drawing_read(Drawing &d, js_val input, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *text, char *why, size_t n) {
    return read_picture(d, input, palette_of(input), false, font, ir, ir_cap, text, why, n);
}

// 動きの表は、使った分だけを IR のすぐ後ろに詰める（1 枚の表は 60 KB あり、ページの数だけは持てない）
bool drawing_page(const Drawing &d, size_t cap, DrawPage *p) {
    const svg_anim_timeline_t &m = d.motion;
    p->ir = d.svg.out_buf, p->ir_len = d.svg.out_len;
    p->nodes = (uint16_t)m.node_count, p->tracks = (uint16_t)m.track_count, p->paths = (uint16_t)m.motion_path_count;
    p->links = (uint8_t)(d.svg.link_count < kLinkMax ? d.svg.link_count : kLinkMax);
    memcpy(p->link, d.svg.link_node, p->links * sizeof *p->link);
    uint8_t *at = d.svg.out_buf + d.svg.out_len;
    p->size = p->ir_len + p->nodes * sizeof *m.nodes + p->tracks * sizeof *m.tracks + p->paths * sizeof *m.motion_paths;
    if (p->size > cap) return false;
    memcpy(at, m.nodes, p->nodes * sizeof *m.nodes), at += p->nodes * sizeof *m.nodes;
    memcpy(at, m.tracks, p->tracks * sizeof *m.tracks), at += p->tracks * sizeof *m.tracks;
    memcpy(at, m.motion_paths, p->paths * sizeof *m.motion_paths);
    return true;
}

void drawing_motion(const DrawPage &p, svg_anim_timeline_t &m) {
    svg_anim_timeline_reset(&m);
    const uint8_t *at = p.ir + p.ir_len;
    memcpy(m.nodes, at, p.nodes * sizeof *m.nodes), at += p.nodes * sizeof *m.nodes;
    memcpy(m.tracks, at, p.tracks * sizeof *m.tracks), at += p.tracks * sizeof *m.tracks;
    memcpy(m.motion_paths, at, p.paths * sizeof *m.motion_paths);
    m.node_count = p.nodes, m.track_count = p.tracks, m.motion_path_count = p.paths;
}

bool deck_read(Deck &k, char mark, js_val input, Drawing &work, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *text, char *why, size_t n) {
    size_t used = 0, said = 0;
    int pages = 0;
    k.pages = 0;
    const int all = js_count(js_get(input, "pages"));
    if (!deck_links(input, &k.plan, &k.answer, text, kSvgMax, why, n)) return false;
    js_iter it = js_iter_begin(js_get(input, "pages"));
    for (js_val v; js_next(&it, nullptr, &v);) {
        if (!page_ready(v)) continue;
        if (pages == kSlides) return snprintf(why, n, "pages は %d ページまで。", kSlides), false;
        const size_t left = ir_cap - used;
        char reason[128];
        if (!read_picture(work, v, palette_of(input), pages + 1 == all, font, ir + used, left < IR_MAX_BUFFER_BYTES ? left : IR_MAX_BUFFER_BYTES, text, reason, sizeof reason))
            return snprintf(why, n, "%d ページ目: %s", pages + 1, reason), false;
        if (!drawing_page(work, left, &k.page[pages])) return snprintf(why, n, "%d ページ目: 全部のページを合わせると、絵が複雑すぎる。", pages + 1), false;
        if (k.page[pages].links != k.plan.page[pages].links)   // 押されたのが何番目の <a> か、分からなくなる
            return snprintf(why, n, "%d ページ目: 押せる所 <a href=\"#...\"> を <defs> や <use> の中に置かない。", pages + 1), false;
        used += (k.page[pages].size + 15) & ~(size_t)15;
        if (used > ir_cap) used = ir_cap;
        char *say = k.say + said + 3;
        const int32_t len = said + 4 < kSayMax ? js_str(js_get(v, "say"), say, kSayMax - said - 3) : (int32_t)kSayMax;
        if (len < 0 || strspn(say, " \n\t\f") == (size_t)len) return snprintf(why, n, "%d ページ目: 話す文 say がない。", pages + 1), false;
        if (said + 3 + (size_t)len >= kSayMax) return snprintf(why, n, "話す文 say が長すぎる。"), false;
        for (char *c = say; *c; c++) if (*c == '\f') *c = ' ';   // 印と間違えない
        say[-3] = '\f', say[-2] = mark, say[-1] = (char)('A' + pages);
        said += 3 + (size_t)len;
        pages++;
    }
    if (!pages) return snprintf(why, n, "pages がない。"), false;
    k.pages = pages;
    return true;
}

bool deck_route(const Deck &k, const char *say, int page, char *out, size_t cap) {
    int route[kSlideMax];
    const int n = page >= 1 && page <= k.plan.pages ? slides_route(k.plan, page - 1, route) : 0;
    size_t o = 0;
    for (int i = 0; i < n; i++) {
        const char *at = say, *end;   // このページの印から、次の印の前まで
        while ((at = strchr(at, '\f')) && at[1] && at[2] != 'A' + route[i]) at++;
        if (!at) continue;
        end = strchr(at + 1, '\f');
        const size_t len = end ? (size_t)(end - at) : strlen(at);
        if (o + len >= cap) return false;
        memcpy(out + o, at, len), o += len;
    }
    out[o] = '\0';
    return o > 0;
}

size_t frame_pack(const uint8_t *packet, size_t n, uint8_t *out, size_t cap) {
    const size_t len = cap > 1 ? ir_cobs_encode(packet, n, out + 1, cap - 1) : 0;
    if (len) out[0] = 0;
    return len ? len + 1 : 0;
}

size_t frame_other(uint8_t type, const void *data, size_t n, uint8_t *out, size_t cap) {
    uint8_t p[sizeof(ir_packet_header_t) + kOtherMax];
    if (n > kOtherMax) return 0;
    ir_packet_header_t h = {IR_MAGIC, IR_PROTOCOL_VERSION, type, 0, (uint32_t)n, 0};   // 種類が ir_packet_type_t にないので、ir_packet_pack は使わない
    memcpy(p, &h, sizeof h), memcpy(p + sizeof h, data, n);
    h.crc32 = ir_crc32(p, sizeof h + n);
    memcpy(p, &h, sizeof h);
    return frame_pack(p, sizeof h + n, out, cap);
}

size_t frame_command(const char *text, uint8_t *out, size_t cap) {
    const size_t n = strlen(text);
    return n < kCommandMax ? frame_other(kPktCommand, text, n, out, cap) : 0;
}

PictureStep picture_take(DrawPicture &p, const char *line) {
    unsigned at, total, crc;
    int head = 0;
    if (sscanf(line, "svgshot %u %u %u %n", &at, &total, &crc, &head) != 3 || !head) return PICTURE_SKIP;
    if (at == 0) p.len = 0, p.total = total, p.crc = crc;
    if (!total || total >= p.cap) return PICTURE_NONE;
    const size_t n = strlen(line + head);
    if (at != p.len || total != p.total || crc != p.crc || !n || n > total - at) return PICTURE_SKIP;
    memcpy(p.text + at, line + head, n);
    p.text[p.len += n] = '\0';
    if (p.len < total) return PICTURE_MORE;
    if (ir_crc32((const uint8_t *)p.text, total) == crc) return PICTURE_DONE;
    p.len = 0;
    return PICTURE_SKIP;
}
