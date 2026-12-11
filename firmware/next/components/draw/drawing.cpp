#include "drawing.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ir_framing.h"

static constexpr float kPi = 3.14159265f;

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

static void swap_signs(char *s) {   // 画面のフォントにない記号を、形の近い字に替える（長くならない）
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

bool drawing_read(Drawing &d, js_val input, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *text, char *why, size_t n) {
    why[0] = '\0';
    d.moves = 0;
    const int32_t len = js_str(js_get(input, "svg"), text, kSvgMax);
    if (len <= 0) return snprintf(why, n, "svg がない。"), false;
    if ((size_t)len >= kSvgMax) return snprintf(why, n, "svg が長すぎる。もっと簡単な絵にする。"), false;
    swap_signs(text);
    svg_interpreter_init(&d.svg, ir, ir_cap);
    if (font) svg_interpreter_set_glyph_provider(&d.svg, svg_ttf_glyph_provider, font);
    if (!strstr(text, "<svg") || !svg_interpreter_compile_svg(&d.svg, text, strlen(text)))
        return snprintf(why, n, d.svg.last_error == SVG_ERR_IR_OVERFLOW ? "絵が複雑すぎる。文字か図形を減らす。" : "svg を読めない。"), false;
    js_iter it = js_iter_begin(js_get(input, "moves"));
    js_val v;
    while (js_next(&it, nullptr, &v)) {
        if (d.moves == kMoves) return snprintf(why, n, "moves は %d 個まで。", kMoves), false;
        if (!read_move(d, v, why, n)) return false;
    }
    if (!font && strstr(text, "<text")) snprintf(why, n, "text の文字は出ていない。");
    return true;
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
    js_iter it = js_iter_begin(js_get(input, "pages"));
    for (js_val v; js_next(&it, nullptr, &v); pages++) {
        if (pages == kPages) return snprintf(why, n, "pages は %d ページまで。", kPages), false;
        const size_t left = ir_cap - used;
        char reason[128];
        if (!drawing_read(work, v, font, ir + used, left < IR_MAX_BUFFER_BYTES ? left : IR_MAX_BUFFER_BYTES, text, reason, sizeof reason))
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
    }
    if (!pages) return snprintf(why, n, "pages がない。"), false;
    k.pages = pages;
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
