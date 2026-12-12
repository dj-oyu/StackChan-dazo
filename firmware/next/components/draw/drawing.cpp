#include "drawing.h"
#include "source.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ir_framing.h"

static constexpr float kPi = 3.14159265f;
static constexpr float kPlain = 0.007f, kPlainMost = 0.16f;   // 字の形で許すずれ。字の大きさに対する割合と、上限

static bool number(js_val v, float *out) {
    char s[32];
    if (js_type(v) != JS_NUM || v.n >= sizeof s) return false;
    memcpy(s, v.p, v.n);
    s[v.n] = '\0';
    *out = strtof(s, nullptr);
    return fabsf(*out) <= 30000;   // Q16.16 に収まる
}

// node の、動かす前の行列。IR を命令ごとに飛ばして探す
static bool base_of(const uint8_t *ir, size_t n, uint16_t node, float out[6]) {
    for (size_t i = 0; i < n;) {
        size_t skip;
        switch (ir[i++]) {
        case IR_OP_SET_VIEWBOX: skip = 16; break;
        case IR_OP_BEGIN_NODE: skip = sizeof node + sizeof(ir_matrix2d_t); break;
        case IR_OP_PUSH_CLIP: skip = 1; break;
        case IR_OP_SET_FILL: skip = 5; break;
        case IR_OP_SET_STROKE_STYLE: skip = 6; break;
        case IR_OP_SET_FILL_GRAD: case IR_OP_SET_FILL_RADIAL_GRAD:   // 最後の 1 バイトが色の数。そのあとに、位置と色が続く
            skip = ir[i - 1] == IR_OP_SET_FILL_GRAD ? 18 : 34;
            if (skip <= n - i) skip += ir[i + skip - 1] * 8u;
            break;
        case IR_OP_REL_MOVE_TO: case IR_OP_REL_LINE_TO: skip = 4; break;
        case IR_OP_SET_STROKE: case IR_OP_MOVE_TO: case IR_OP_LINE_TO: case IR_OP_REL_QUAD_TO: skip = 8; break;
        case IR_OP_REL_CUBIC_TO: case IR_OP_REPLAY_PATH: skip = 12; break;
        case IR_OP_QUAD_TO: skip = 16; break;
        case IR_OP_CUBIC_TO: skip = 24; break;
        case IR_OP_END_NODE: case IR_OP_POP_CLIP: case IR_OP_CLOSE_PATH: case IR_OP_DRAW_PATH: skip = 0; break;
        default: return false;
        }
        if (skip > n - i) return false;
        if (ir[i - 1] == IR_OP_BEGIN_NODE && memcmp(ir + i, &node, sizeof node) == 0) {
            int32_t q[6];
            memcpy(q, ir + i + sizeof node, sizeof q);
            for (int k = 0; k < 6; k++) out[k] = Q16_16_TO_FLOAT(q[k]);
            return true;
        }
        i += skip;
    }
    return false;
}

static bool read_move(Drawing &d, js_val v, char *why, size_t n) {
    static const char *const NAMES[MOVE_KINDS] = {"spin", "swing", "slide", "flow", "blink"};
    DrawMove m = {};
    char id[SVG_MAX_ID_NAME_LEN] = "";
    js_str(js_get(v, "id"), id, sizeof id);
    js_val kind = js_get(v, "move");
    int k = 0;
    while (k < MOVE_KINDS && !js_str_eq(kind, NAMES[k])) k++;
    if (k == MOVE_KINDS) return snprintf(why, n, "moves の move は spin、swing、slide、flow、blink のどれか。"), false;
    m.kind = (MoveKind)k;
    m.node = svg_interpreter_find_node_id(&d.svg, id);
    if (!m.node || !base_of(d.svg.out_buf, d.svg.out_len, m.node, m.base)) return snprintf(why, n, "svg の中に id「%s」がない（使える id は %u 個まで）。", id, (unsigned)SVG_MAX_ID_ENTRIES), false;
    for (int i = 0; i < d.moves; i++)
        if (d.move[i].node == m.node) return snprintf(why, n, "id「%s」に動きが 2 つある。1 つにする。", id), false;
    if (!number(js_get(v, "seconds"), &m.seconds) || m.seconds < 0.2f) return snprintf(why, n, "id「%s」の seconds は 0.2 以上の数にする。", id), false;
    const bool turns = m.kind == MOVE_SPIN || m.kind == MOVE_SWING, goes = m.kind == MOVE_SLIDE || m.kind == MOVE_FLOW;
    if (turns && (!number(js_get(v, "cx"), &m.cx) || !number(js_get(v, "cy"), &m.cy))) return snprintf(why, n, "id「%s」の回る中心 cx と cy がない。", id), false;
    if (turns && !number(js_get(v, "degrees"), &m.degrees)) m.degrees = m.kind == MOVE_SPIN ? 360 : 20;
    if (goes) {
        const bool x = number(js_get(v, "dx"), &m.dx), y = number(js_get(v, "dy"), &m.dy);   // 片方だけなら、もう片方は 0
        if (!x && !y) return snprintf(why, n, "id「%s」の動く先 dx と dy がない。", id), false;
    }
    d.move[d.moves++] = m;
    return true;
}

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
    d.moves = 0;
    swap_signs(text);
    if (!paint(text, kSvgMax, p)) return snprintf(why, n, "svg が長すぎる。もっと簡単な絵にする。"), false;
    svg_interpreter_init(&d.svg, ir, ir_cap);
    if (font) svg_interpreter_set_glyph_provider(&d.svg, plain_glyph, font);
    if (strstr(text, "<svg") && svg_interpreter_compile_svg(&d.svg, text, strlen(text))) return true;
    return snprintf(why, n, d.svg.last_error == SVG_ERR_IR_OVERFLOW ? "絵が複雑すぎる。文字か図形を減らす。" : "svg を読めない。"), false;
}

bool drawing_moves(Drawing &d, js_val moves, float k, float x, float y, char *why, size_t n) {
    js_iter it = js_iter_begin(moves);
    for (js_val v; js_next(&it, nullptr, &v);) {
        if (d.moves == kMoves) return snprintf(why, n, "moves は %d 個まで。", kMoves), false;
        if (!read_move(d, v, why, n)) return false;
        DrawMove &m = d.move[d.moves - 1];
        m.cx = m.cx * k + x, m.cy = m.cy * k + y, m.dx *= k, m.dy *= k;
    }
    return true;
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

static bool read_picture(Drawing &d, js_val input, const Palette &p, bool again, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *text, char *why, size_t n) {
    why[0] = '\0';
    const int32_t len = js_str(js_get(input, "svg"), text, kSvgMax);
    if (len <= 0) return snprintf(why, n, "svg がない。"), false;
    if ((size_t)len >= kSvgMax) return snprintf(why, n, "svg が長すぎる。もっと簡単な絵にする。"), false;
    if (again && (size_t)len + kAgain < kSvgMax) add_again(text);
    if (!drawing_svg(d, text, p, font, ir, ir_cap, why, n)) return false;
    if (!drawing_moves(d, js_get(input, "moves"), 1, 0, 0, why, n)) return false;
    if (!font && strstr(text, "<text")) snprintf(why, n, "text の文字は出ていない。");
    return true;
}

bool drawing_read(Drawing &d, js_val input, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *text, char *why, size_t n) {
    return read_picture(d, input, palette_of(input), false, font, ir, ir_cap, text, why, n);
}

DrawPage drawing_page(const Drawing &d) {
    DrawPage p;
    p.ir = d.svg.out_buf, p.ir_len = d.svg.out_len, p.moves = d.moves;
    memcpy(p.move, d.move, sizeof p.move);
    return p;
}

bool deck_read(Deck &k, char mark, js_val input, Drawing &work, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *text, char *why, size_t n) {
    size_t used = 0, said = 0;
    int pages = 0;
    k.pages = 0;
    char waiting[200];
    const int wait = deck_waiting(input, waiting, sizeof waiting), all = js_count(js_get(input, "pages")) - wait;
    if (!all && wait) return snprintf(why, n, "骨組みを預かった。画面に出せるページはまだないので、svg と say を書く。"), false;
    js_iter it = js_iter_begin(js_get(input, "pages"));
    for (js_val v; js_next(&it, nullptr, &v);) {
        if (!page_ready(v)) continue;
        if (pages == kSlides) return snprintf(why, n, "pages は %d ページまで。", kSlides), false;
        const size_t left = ir_cap - used;
        char reason[128];
        if (!read_picture(work, v, palette_of(input), pages + 1 == all, font, ir + used, left < IR_MAX_BUFFER_BYTES ? left : IR_MAX_BUFFER_BYTES, text, reason, sizeof reason))
            return snprintf(why, n, "%d ページ目: %s", pages + 1, reason), false;
        k.page[pages] = drawing_page(work);
        used += (work.svg.out_len + 15) & ~(size_t)15;
        if (used > ir_cap) used = ir_cap;
        char *say = k.say + said + 2;
        const int32_t len = said + 3 < kSayMax ? js_str(js_get(v, "say"), say, kSayMax - said - 2) : (int32_t)kSayMax;
        if (len < 0 || strspn(say, " \n\t\f") == (size_t)len) return snprintf(why, n, "%d ページ目: 話す文 say がない。", pages + 1), false;
        if (said + 2 + (size_t)len >= kSayMax) return snprintf(why, n, "話す文 say が長すぎる。"), false;
        for (char *c = say; *c; c++) if (*c == '\f') *c = ' ';   // 印と間違えない
        say[-2] = '\f', say[-1] = mark;
        said += 2 + (size_t)len;
        pages++;
    }
    if (!pages) return snprintf(why, n, "pages がない。"), false;
    k.pages = pages;
    return true;
}

bool deck_say(const Deck &k, int page, char *out, size_t cap) {
    const char *from = k.say;
    for (int i = 1; from && i < page; i++) from = strchr(from + 1, '\f');
    if (!from || page < 1 || !*from || strlen(from) + 2 * (size_t)page > cap) return false;
    for (int i = 1; i < page; i++) *out++ = k.say[0], *out++ = k.say[1];
    strcpy(out, from);
    return true;
}

static int32_t q16(float f) { return f > 32767 ? INT32_MAX : f < -32767 ? -INT32_MAX : (int32_t)lrintf(f * 65536); }

ir_matrix2d_t drawing_at(const DrawMove &m, float t) {
    const float turn = t / m.seconds, phase = turn - floorf(turn), wave = sinf(phase * 2 * kPi);
    const float *b = m.base;
    float c = 1, s = 0, tx = 0, ty = 0;   // 動き。このあと、元の行列の左から掛ける
    switch (m.kind) {
    case MOVE_SPIN: case MOVE_SWING: {
        const float a = m.degrees * (m.kind == MOVE_SPIN ? phase : wave) * kPi / 180;
        c = cosf(a), s = sinf(a);
        tx = m.cx - c * m.cx + s * m.cy, ty = m.cy - s * m.cx - c * m.cy;
        break;
    }
    case MOVE_SLIDE: case MOVE_FLOW: {
        const float k = m.kind == MOVE_FLOW ? phase : (1 - cosf(phase * 2 * kPi)) / 2;
        tx = m.dx * k, ty = m.dy * k;
        break;
    }
    default: tx = phase < 0.5f ? 0 : 30000;   // 点滅: 消えている間は画面の外に置く（大きさを 0 にすると、線の太さの点が残る）
    }
    ir_matrix2d_t r;
    r.a = q16(c * b[0] - s * b[1]), r.b = q16(s * b[0] + c * b[1]);
    r.c = q16(c * b[2] - s * b[3]), r.d = q16(s * b[2] + c * b[3]);
    r.tx = q16(c * b[4] - s * b[5] + tx), r.ty = q16(s * b[4] + c * b[5] + ty);
    return r;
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
