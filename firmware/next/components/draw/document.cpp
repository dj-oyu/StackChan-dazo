#include "document.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// 色は役目の名前で書き、本当の色はページを組んだあとに palette.cpp が当てはめる。形は、ユーザーの好みの HTML 文書に倣う: 角は丸めない、太い線、大きな数字
static const char *const PANEL = "var(--panel)", *const HEAD = "var(--head)", *const LINE = "var(--line)", *const MAIN = "var(--c1)", *const SUB = "var(--c2)", *const INK = "var(--ink)",
    *const MUTED = "var(--dim)", *const FAINT = "var(--faint)", *const AMBER = "var(--warn)", *const GLOW = "var(--glow)", *const TONE[kTones] = {MAIN, SUB, "var(--c3)", "var(--c4)", "var(--c5)"};   // TONE は、章や数字のカードに順に使う色

static constexpr float kLeft = 28, kTop = 26, kFoot = 42;   // 余白。下には、題とページの番号が入る
static constexpr int kFields = 8;
static constexpr int kIrPage = 60 * 1024;   // 1 ページの IR の見積もりの上限

struct Str { const char *p, *end; };
struct Look { float size, line; const char *color, *strong; bool bold; };   // 字の大きさ、行の高さ、色、** で囲んだ字の色
static const Look BODY = {19, 31, INK, "#FFFFFF", false}, SMALL = {16, 25, MUTED, INK, false}, NOTE = {14, 22, FAINT, FAINT, false},
    NAME = {19, 28, INK, SUB, true}, LABEL = {14, 20, SUB, SUB, true}, CELL = {16, 24, INK, SUB, false};

struct Doc {
    DocWork *o;
    svg_ttf_font_t *font;
    float width, height, y;
    float zoom;              // 画面のピクセルとの比
    float lead, air, pad;    // 行の高さ、間隔、枠の中の余白の倍率（ページごとに変わる）
    float space, skipped;    // 次のかたまりの前に空ける間隔 / 空けた高さ
    int fit;                 // 測るときの詰め具合（Piece の at の何番目か）
    int n;                   // 置いたかたまりの数
    bool turned;             // 次のかたまりのために、もうページを替えた
    bool glue, wish;         // 次のかたまりの前では切らない / 切りたい（---）
    int page, want, pages;   // 今のページ / 描くページ（0 なら、測るだけ）/ 全部のページ
    int chapter, step;
    Str title;
    struct { int no; float k, x, y; } window[kPictures];   // 描いたページの絵と、その倍率と位置
    int windows;
    char *out;
    size_t len;
};

// 詰め具合 t（PageFit）から。1 までは行の間も広げ、その先は、枠の中の余白と間隔だけを広げる
static float lead(float t) { return 1 + 0.13f * fminf(t, 1) + 0.04f * fmaxf(t - 1, 0); }
static float air(float t) { return 1 + (t < 0 ? 0.55f : 0.9f) * t; }
static float padding(float t) { return 1 + 0.35f * fminf(t, 1) + 1.1f * fmaxf(t - 1, 0); }
static int tone_no(const Doc &d) { return d.chapter ? (d.chapter - 1) % kTones : 0; }
static const char *tone(const Doc &d) { return TONE[tone_no(d)]; }   // 今の章の色
static float bottom(const Doc &d) { return d.height - kFoot; }
static float inner(const Doc &d) { return d.width - 2 * kLeft; }
static float high(const Doc &d, const Look &l) { return l.line * d.lead; }   // 1 行の高さ

__attribute__((format(printf, 2, 3))) static void put(Doc &d, const char *fmt, ...) {
    if (d.page != d.want || d.len >= kSvgMax) return;
    va_list a;
    va_start(a, fmt);
    d.len += (size_t)vsnprintf(d.out + d.len, kSvgMax - d.len, fmt, a);
    va_end(a);
}
static void box(Doc &d, float x, float y, float w, float h, const char *fill) {
    put(d, "<rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\" fill=\"%s\"/>", x, y, w, h, fill);
}

static uint32_t next(const char *&p, const char *end) {   // UTF-8 の 1 字。壊れていれば、1 バイトずつ進む
    const uint8_t c = (uint8_t)*p;
    const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (end - p <= more) return p = end, 0;
    uint32_t u = more == 3 ? c & 7 : more == 2 ? c & 15 : more ? c & 31 : c;
    for (int i = 1; i <= more; i++) u = u << 6 | ((uint8_t)p[i] & 63);
    p += more + 1;
    return u;
}
static const DocGlyph &glyph(const Doc &d, uint32_t c) {
    static const DocGlyph NONE = {};
    if (!c) return NONE;
    uint32_t i = c * 2654435761u >> 21;   // kGlyphs = 2^11
    for (int tries = 0; tries < 16 && d.o->glyph[i].code && d.o->glyph[i].code != c; tries++) i = (i + 1) % kGlyphs;
    DocGlyph &g = d.o->glyph[i];
    if (g.code == c) return g;
    static const svg_glyph_sink_t COUNT = {
        [](void *n, float, float) { return *(int *)n += 6, true; }, [](void *n, float, float) { return *(int *)n += 5, true; },
        [](void *n, float, float, float, float) { return *(int *)n += 9, true; }, [](void *n, float, float, float, float, float, float) { return *(int *)n += 13, true; },
        [](void *n) { return *(int *)n += 1, true; }};
    g = {c, 0, 5};
    if (!plain_glyph(c, 16, &COUNT, &g.bytes, &g.advance, d.font)) g.advance = 0;
    g.advance /= 16;
    return g;
}
static float advance(const Doc &d, uint32_t c, float size) { return glyph(d, c).advance * size; }
static bool mark(const char *&p, const char *end) {   // ** を飛ばす
    if (end - p < 2 || p[0] != '*' || p[1] != '*') return false;
    p += 2;
    return true;
}
static float measure(const Doc &d, Str s, float size) {
    float w = 0;
    while (s.p < s.end) if (!mark(s.p, s.end)) w += advance(d, next(s.p, s.end), size);
    return w;
}

static bool among(uint32_t c, const char *set) {
    for (const char *end = set + strlen(set); set < end;) if (next(set, end) == c) return true;
    return false;
}
static bool may_break(uint32_t a, uint32_t b) {   // a と b の間で行を替えてよいか
    if (b == ' ' || among(b, "、。，．・：；？！）」』】〉》〕ーぁぃぅぇぉっゃゅょァィゥェォッャュョヶ々〜…％℃!?,.:;)]}%")) return false;
    if (among(a, "（「『【〈《〔([{")) return false;
    return a == ' ' || a >= 0x2E80 || b >= 0x2E80 || a == '/' || a == '-';
}
static const char *cut_line(const Doc &d, const char *p, const char *end, float size, float w) {   // p から始まる行の終わり
    const char *ok = nullptr;
    float x = 0;
    for (uint32_t was = 0; p < end;) {
        const char *at = p;
        if (mark(p, end)) continue;
        const uint32_t c = next(p, end);
        if (was && may_break(was, c)) ok = at;
        x += advance(d, c, size);
        if (x > w && was && c != ' ') return ok ? ok : at;
        was = c;
    }
    return end;
}

static const char *line_end(const Doc &d, const char *p, const char *end, float size, float w) {
    DocLine &l = d.o->line[((uint32_t)(p - d.o->text) * 31 + (uint32_t)(w * 8) * 7 + (uint32_t)(size * 4)) % kLines];
    if (l.p != p || l.end != end || l.size != size || l.w != w) l = {p, end, cut_line(d, p, end, size, w), size, w};
    return l.cut;
}

static void run(Doc &d, float x, float y, Str s, const Look &l, bool strong) {   // 同じ見た目の続き。太字は、同じ色の線で太らせる（フォントは 1 つの太さしかない）
    const char *color = strong ? l.strong : l.color;
    put(d, "<text x=\"%.1f\" y=\"%.1f\" font-size=\"%g\" fill=\"%s\"", x, y, l.size, color);
    if (l.bold || strong) put(d, " stroke=\"%s\" stroke-width=\"%.2f\"", color, l.size * (l.size < 16 ? 0.025f : 0.045f));   // 小さな字は、つぶれないように
    put(d, ">");
    for (; s.p < s.end; s.p++) {
        if (*s.p == '<') put(d, "&lt;");
        else if (*s.p == '&') put(d, "&amp;");
        else put(d, "%c", *s.p);
    }
    put(d, "</text>");
}
static bool line(Doc &d, float x, float y, Str s, const Look &l, bool strong) {   // 1 行。y は行の上の端。行の終わりで ** の中なら true
    if (d.page != d.want) {   // 描かないページでは、** の数だけを見る
        while (s.p < s.end) if (mark(s.p, s.end)) strong = !strong; else s.p++;
        return strong;
    }
    float w = 0;
    const char *from = s.p, *p = s.p;
    const float base = y + high(d, l) / 2 + l.size * 0.36f;
    while (true) {
        const char *at = p;
        const bool turn = p < s.end && mark(p, s.end);
        if (p < s.end && !turn) {
            const uint32_t c = next(p, s.end);
            if (at == from && c == ' ') { x += advance(d, c, l.size); from = p; }   // 頭の空白は、変換で捨てられる
            else w += advance(d, c, l.size);
            continue;
        }
        if (turn ? at > from : p > from) run(d, x, base, {from, turn ? at : p}, l, strong);
        if (!turn) return strong;
        x += w, w = 0, from = p, strong = !strong;
    }
}
static int weigh(const Doc &d, Str s) {   // 描いたときの IR の大きさ
    int n = 20;
    while (s.p < s.end) if (!mark(s.p, s.end)) n += glyph(d, next(s.p, s.end)).bytes;
    return n;
}
static const char *skip(const char *p, const char *end) { while (p < end && *p == ' ') p++; return p; }

// 折り返した文。高さを返す。draw が false なら、測るだけ
static float text(Doc &d, float x, float y, float w, Str s, const Look &l, bool draw) {
    float h = 0;
    bool strong = false;
    while ((s.p = skip(s.p, s.end)) < s.end) {
        const char *e = line_end(d, s.p, s.end, l.size, w);
        if (draw) strong = line(d, x, y + h, {s.p, e}, l, strong);
        h += high(d, l);
        s.p = e;
    }
    return h;
}
static float longest(const Doc &d, Str s, float size) {   // 途中で切れない部分のうち、いちばん長いものの幅
    float most = 0, w = 0;
    for (uint32_t was = 0; s.p < s.end;) {
        if (mark(s.p, s.end)) continue;
        const uint32_t c = next(s.p, s.end);
        if (was && may_break(was, c)) w = 0;
        if (c != ' ') most = fmaxf(most, w += advance(d, c, size));
        was = c;
    }
    return most;
}
static float balanced(const Doc &d, float w, Str s, const Look &l) {   // 見出しの最後の行が 1 字だけにならないよう、行の数が増えない所まで幅を狭める
    Doc t = d;
    const float h = text(t, 0, 0, w, s, l, false);
    while (w > 8 * l.size && text(t, 0, 0, w - l.size / 2, s, l, false) == h) w -= l.size / 2;
    return w;
}

static void page_foot(Doc &d, bool number, const char *color = SUB) {   // どこまで読んだかの帯と、ページ番号
    if (d.pages < 2) return;
    box(d, 0, 0, d.width * d.page / d.pages, 4, "var(--fade)");
    if (!number) return;
    char no[32];
    const int n = snprintf(no, sizeof no, "%d / %d", d.page, d.pages);
    const float was = d.lead;
    d.lead = 1;
    line(d, kLeft, d.height - 27, {no, no + n}, {LABEL.size, LABEL.line, color, color, true}, false);
    if (d.page > 1 && d.title.p) line(d, kLeft + 64, d.height - 27, {d.title.p, line_end(d, d.title.p, d.title.end, NOTE.size, inner(d) - 64)}, NOTE, false);
    d.lead = was;
}
static void start_page(Doc &d) {
    d.page++;
    d.y = kTop;
    if (!d.want) return;
    const PageFit &f = d.o->page[d.page - 1];
    d.lead = lead(f.t), d.air = air(f.t), d.pad = padding(f.t);
    put(d, "<svg viewBox=\"0 0 %g %g\">", d.width, d.height);
    page_foot(d, true);
}
// 次のかたまりからページが替わるなら、先に替える。行の高さや余白はページごとに違うので、かたまりの高さを計算する前に呼ぶ
static void ready(Doc &d) {
    if (d.turned || !d.want || !d.n || d.page >= d.pages || d.o->page[d.page].first != d.n) return;
    put(d, "</svg>");
    start_page(d);
    d.turned = true;
}
// これ以上は分けないかたまりを始める。cost は、この前でページを替えるときの損。ページが替わったら true
static bool piece(Doc &d, float cost, int bytes, float again = 0, bool picture = false) {
    ready(d);
    const int i = d.n++;
    if (i >= kPieces) return false;
    Piece &p = d.o->piece[i];
    const bool turn = d.turned;
    if (!d.want && i) d.o->piece[i - 1].end[d.fit] = d.y;
    d.skipped = turn || !i || d.space <= 0 ? 0 : d.space * d.air;
    d.y += d.skipped;
    if (!d.want) {
        p.at[d.fit] = d.y, p.again[d.fit] = again;
        p.cost = d.glue ? kNever : d.wish ? -12 : cost;
        p.bytes = bytes, p.picture = picture;
    }
    d.space = 0, d.glue = d.wish = d.turned = false;
    return turn;
}
static void gap(Doc &d, float h) { d.space += h; }

// 折り返した文を、1 行ずつのかたまりで置く。first は初めの行の前で切る損。1 行だけが前や次のページに残るのは避ける。before(高さ, 初めか, 終わりか) は、字の下に敷くもの
template <class F> static void flow(Doc &d, Str s, float x, float w, const Look &l, float first, float indent, F before) {
    bool strong = false;
    s.p = skip(s.p, s.end);
    for (int i = 0; s.p < s.end; i++) {
        const char *e = line_end(d, s.p, s.end, l.size, i ? w : w - indent), *more = skip(e, s.end);
        const bool last = more >= s.end;
        piece(d, !i ? first : i == 1 || last ? 9 : 3, weigh(d, {s.p, e}));
        before(high(d, l), !i, last);
        strong = line(d, i ? x : x + indent, d.y, {s.p, e}, l, strong);
        d.y += high(d, l);
        s.p = more;
    }
}

static int fields(Str s, Str *f, int most) {   // 「 | 」で分ける
    int n = 0;
    while (n < most) {
        const char *bar = n + 1 < most ? (const char *)memchr(s.p, '|', (size_t)(s.end - s.p)) : nullptr;
        Str v = {skip(s.p, s.end), bar ? bar : s.end};
        while (v.end > v.p && v.end[-1] == ' ') v.end--;
        f[n++] = v;
        if (!bar) break;
        s.p = bar + 1;
    }
    for (int i = n; i < most; i++) f[i] = {s.end, s.end};
    return n;
}

static void cover(Doc &d, Str s) {   // # 題名 | 小さな札 | 言いたいこと
    Str f[3];
    fields(s, f, 3);
    if (!d.title.p) d.title = f[0];
    const Look label = {LABEL.size, LABEL.line, GLOW, GLOW, true};
    Look big = {fminf(68, d.height * 0.16f), 0, INK, GLOW, true};
    const float w = measure(d, f[0], big.size);
    if (w > inner(d)) big.size = fmaxf(w > 2 * inner(d) ? 30 : 34, floorf(big.size * inner(d) / w));
    big.line = big.size * 1.25f;
    const Look claim = {fminf(26, big.size * 0.7f), 39, INK, GLOW, true};
    const float cw = balanced(d, inner(d), f[2], claim), bw = balanced(d, inner(d), f[0], big);
    piece(d, -6, weigh(d, s));
    const bool top = d.n == 1, alone = d.want && top && d.pages > 1 && d.o->page[1].first == 1;
    const float h = 6 + 10 * d.air + text(d, 0, 0, inner(d), f[1], LABEL, false) + text(d, 0, 0, bw, f[0], big, false) + text(d, 0, 0, cw, f[2], claim, false);
    if (top) box(d, 0, 0, d.width, alone ? d.height : d.y + h, "var(--deep)");
    if (top) page_foot(d, alone, GLOW);   // 上の面で隠れた分
    if (alone) d.y += fmaxf(0, bottom(d) - d.y - h - 6) / 2;   // 表紙だけのページは、上下のまん中に置く
    d.y += text(d, kLeft, d.y, inner(d), f[1], label, true);
    d.y += text(d, kLeft, d.y, bw, f[0], big, true) + 6;
    d.y += text(d, kLeft, d.y, cw, f[2], claim, true) + 10 * d.air;
    box(d, 0, d.y, d.width, 6, "var(--fade)");
    d.y += 6;
    gap(d, 16);
}

static void chapter(Doc &d, Str s) {   // ## 見出し | 小さな札
    ready(d);
    Str f[2];
    fields(s, f, 2);
    const Look name = {26, 37, INK, SUB, true};
    char no[16];
    const int n = snprintf(no, sizeof no, "%02d", ++d.chapter);
    const float x = kLeft + 78, w = balanced(d, inner(d) - 78, f[0], name);
    const float h = text(d, 0, 0, w, f[1], LABEL, false) + text(d, 0, 0, w, f[0], name, false);
    gap(d, 18);
    piece(d, -4, weigh(d, s) + 200);
    char fade[24];
    snprintf(fade, sizeof fade, tone_no(d) ? "url(#fade%d)" : "url(#fade)", tone_no(d));
    box(d, kLeft, d.y, inner(d), 3, fade);
    put(d, "<text x=\"%g\" y=\"%.1f\" font-size=\"54\" fill=\"none\" stroke=\"%s\" stroke-width=\"2\">%.*s</text>", kLeft, d.y + 56, tone(d), n, no);
    const float top = d.y + 10 + fmaxf(52 - h, 0) / 2, y = top + text(d, x, top, w, f[1], {LABEL.size, LABEL.line, tone(d), tone(d), true}, true);
    text(d, x, y, w, f[0], name, true);
    d.y += 20 + fmaxf(h, 52);
    d.glue = true;   // 見出しだけをページの下に残さない
}

static void paragraph(Doc &d, Str s, const Look &l) {
    float indent = 0;
    const char *close = *s.p == '[' ? (const char *)memchr(s.p, ']', (size_t)(s.end - s.p)) : nullptr;
    const Str tag = {s.p + 1, close};
    if (close && close - s.p < 24) indent = measure(d, tag, 14) + 24, s.p = close + 1;
    flow(d, s, kLeft, inner(d), l, 0, indent, [&](float h, bool first, bool) {
        if (!first || !indent) return;
        put(d, "<rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"20\" fill=\"none\" stroke=\"%s\"/>", kLeft + .5f, d.y + h / 2 - 10, indent - 10, SUB);
        line(d, kLeft + 7, d.y, tag, {14, l.line, SUB, SUB, true}, false);
    });
    gap(d, 10);
}

static void bullet(Doc &d, Str s, float cost, const Look &l = BODY) {
    flow(d, s, kLeft + 26, inner(d) - 26, l, cost, 0, [&](float h, bool first, bool) { if (first) box(d, kLeft + 4, d.y + h / 2 - 4, 8, 8, tone(d)); });
    gap(d, 6);
}

static void boxed(Doc &d, Str s, bool warn) {   // ! 見出し | 文（太い枠） / > 文（左に太い線）。長ければ、行の間で次のページに続く
    ready(d);
    Str f[2] = {s, s};
    if (warn) fields(s, f, 2); else f[0].p = f[0].end;
    const Look name = {19, 30, AMBER, AMBER, true}, body = {19, 31, warn ? MUTED : INK, warn ? INK : "#FFFFFF", false};
    const float x = kLeft + 22, w = inner(d) - 44, pad = 12 * d.pad;
    auto strip = [&](float y, float h, bool first, bool last) {   // 継ぎ目が見えないよう、下へ 1 だけ重ねる
        const float side = warn ? 2 : 6, right = kLeft + inner(d);
        box(d, kLeft + side, y, inner(d) - side - (warn ? 2 : 0), h + !last, PANEL);
        box(d, kLeft, y, side, h + !last, warn ? AMBER : SUB);
        if (!warn) return;
        box(d, right - 2, y, 2, h + !last, AMBER);
        if (first) box(d, kLeft, y, inner(d), 2, AMBER);
        if (last) box(d, kLeft, y + h - 2, inner(d), 2, AMBER);
    };
    gap(d, 4);
    const bool alone = skip(f[1].p, f[1].end) >= f[1].end;
    piece(d, 1, weigh(d, f[0]));
    const float h = text(d, 0, 0, w, f[0], name, false);
    strip(d.y, pad + h + (alone ? pad : 0), true, alone);
    text(d, x, d.y + pad, w, f[0], name, true);
    d.y += pad + h + (alone ? pad : 0);
    d.glue = true;
    flow(d, f[1], x, w, body, 1, 0, [&](float lh, bool, bool last) { strip(d.y, lh + (last ? pad : 0), false, last); });
    if (!alone) d.y += pad;
    gap(d, 14);
}

static void event(Doc &d, Str s, bool more) {   // @ 日付 | 出来事 | 文
    ready(d);
    Str f[3];
    fields(s, f, 3);
    const float x = kLeft + 32, w = inner(d) - 32;
    const float h = text(d, 0, 0, w, f[0], LABEL, false) + text(d, 0, 0, w, f[1], NAME, false);
    const bool turn = piece(d, more ? 1.5f : 0, weigh(d, s) / 2);
    const float up = more && !turn ? d.skipped : -4;   // 前の出来事と線でつなぐ
    box(d, kLeft + 7, d.y - up, 3, h + up + 1, LINE);
    box(d, kLeft + 2, d.y + high(d, LABEL) / 2 - 6, 13, 13, tone(d));
    const float y = d.y + text(d, x, d.y, w, f[0], LABEL, true);
    text(d, x, y, w, f[1], NAME, true);
    d.y += h;
    d.glue = true;
    flow(d, f[2], x, w, SMALL, 0, 0, [&](float lh, bool, bool) { box(d, kLeft + 7, d.y, 3, lh + 1, LINE); });
    d.glue = false;
    gap(d, 12);
}

static void step(Doc &d, Str s, bool more) {   // 1. やること | 説明
    Str f[2];
    fields(s, f, 2);
    const float x = kLeft + 58, w = inner(d) - 58;
    piece(d, more ? 1.5f : 0, weigh(d, f[0]) + 200);
    const int page = d.page;
    const float top = d.y;
    char no[16];
    const int n = snprintf(no, sizeof no, "%02d", ++d.step);
    line(d, kLeft, d.y + (high(d, NAME) - 38 * d.lead) / 2 + 2, {no, no + n}, {34, 38, tone(d), tone(d), true}, false);
    d.y += text(d, x, d.y, w, f[0], NAME, true);
    d.glue = true;
    flow(d, f[1], x, w, SMALL, 0, 0, [](float, bool, bool) {});
    d.glue = false;
    if (d.page == page) d.y = fmaxf(d.y, top + 34);
    gap(d, 12);
}

static float number_cell(Doc &d, float x, float y, float w, const Str *f, const char *color, bool draw) {   // = 数 | 単位 | 名前 | 説明
    Look big = {50, 54, INK, SUB, true}, unit = {20, 54, color, color, true};
    const float nw = measure(d, f[0], big.size), uw = measure(d, f[1], unit.size);
    if (nw + uw + 8 > w) big.size = fmaxf(20, big.size * (w - uw - 8) / nw);
    if (draw) {
        line(d, x, y, f[0], big, false);
        unit.line = 54 + (big.size - unit.size) * 0.72f;   // 数字と下をそろえる
        line(d, x + measure(d, f[0], big.size) + 7, y, f[1], unit, false);
    }
    float h = 56 * d.lead;
    h += text(d, x, y + h, w, f[2], {16, 24, INK, SUB, true}, draw);
    return h + text(d, x, y + h, w, f[3], NOTE, draw);
}
static float word_cell(Doc &d, float x, float y, float w, const Str *f, const char *, bool draw) {   // : 言葉 | 小さな札 | 説明
    const float nw = measure(d, f[0], NAME.size) + 12;
    const bool beside = nw + measure(d, f[1], LABEL.size) <= w;
    float h = text(d, x, y, w, f[0], NAME, draw);
    if (beside) { if (draw) line(d, x + nw, y + 1, f[1], {LABEL.size, NAME.line, SUB, SUB, true}, false); }
    else h += text(d, x, y + h, w, f[1], LABEL, draw);
    return h + text(d, x, y + h, w, f[2], SMALL, draw);
}
static void grid(Doc &d, const Str *cell, int n, bool numbers) {   // ます目に並べる。1 段ごとに 1 つのかたまり
    const int fit = (int)(inner(d) / (numbers ? 185 : 235)), most = fit < 1 ? 1 : numbers || n == 3 ? (fit < 3 ? fit : 3) : fit < 2 ? fit : 2;
    const int cols = n < most ? n : n == 4 && most > 2 ? 2 : most;
    const float w = (inner(d) - 2) / cols;
    auto draw = numbers ? number_cell : word_cell;
    gap(d, 2);
    for (int i = 0; i < n; i += cols) {
        ready(d);
        const int here = n - i < cols ? n - i : cols;   // 最後の段は、ある数だけで横いっぱいに並べる
        const float cw = (inner(d) - 2) / here;
        Str f[3][4];
        float h = 0;
        int bytes = 0;
        for (int k = 0; k < here; k++) {
            fields(cell[i + k], f[k], numbers ? 4 : 3);
            h = fmaxf(h, draw(d, 0, 0, (n > cols && here == cols ? w : cw) - 34, f[k], INK, false));
            bytes += weigh(d, cell[i + k]);
        }
        piece(d, i ? 6 : 0, bytes);
        const float pad = 12 * d.pad;
        h += 2 * pad;
        box(d, kLeft, d.y, inner(d), h + 2, LINE);
        for (int k = 0; k < here; k++) {
            const float x = kLeft + 2 + k * cw;
            box(d, x, d.y + 2, cw - 2, h - 2, PANEL);
            draw(d, x + 15, d.y + pad, cw - 34, f[k], TONE[(i + k + 1) % kTones], true);
        }
        d.y += h;
    }
    d.y += 2;
    gap(d, 14);
}

static int row_cells(Str s, Str *f) {   // | a | b |
    if (*s.p == '|') s.p++;
    while (s.end > s.p && s.end[-1] == ' ') s.end--;
    if (s.end > s.p && s.end[-1] == '|') s.end--;
    return fields(s, f, kFields);
}
static void table(Doc &d, const Str *row, int n) {   // 1 行目は見出し。ページが替わったら、見出しをもう一度出す
    Str f[kFields];
    Look body = CELL, head = {16, 24, INK, SUB, true};
    float w[kFields], least[kFields], total, need, side;
    const float all = inner(d) - 4;
    const int cols = row_cells(row[0], f);
    for (;; body.size -= 1, body.line -= 1.5f) {   // 単語が切れるほど狭ければ、字を小さくする
        side = body.size * 0.7f, total = need = 0;
        for (int c = 0; c < cols; c++) w[c] = least[c] = 0;
        for (int i = 0; i < n; i++) {
            row_cells(row[i], f);
            for (int c = 0; c < cols; c++) w[c] = fmaxf(w[c], measure(d, f[c], body.size) + 2 * side + 2), least[c] = fmaxf(least[c], longest(d, f[c], body.size) + 2 * side + 2);
        }
        for (int c = 0; c < cols; c++) total += w[c], need += least[c];
        if (need <= all || body.size <= 13) break;
    }
    head.size = body.size, head.line = body.line;
    const float share = (all - need) / fmaxf(total - need, 1);   // 入りきらなければ、単語が切れない幅を先に取り、残りを分ける
    for (int c = 0; c < cols; c++) w[c] = total <= all ? w[c] * all / total : need < all ? least[c] + (w[c] - least[c]) * share : least[c] * all / need;
    auto draw = [&](int i, bool show) {
        const Look &l = i ? body : head;
        const float pad = 6 * d.pad;
        row_cells(row[i], f);
        float h = 0, x = kLeft + 2;
        for (int c = 0; c < cols; c++) h = fmaxf(h, text(d, 0, 0, w[c] - 2 * side, f[c], l, false));
        h += 2 * pad;
        if (!show) return h;
        box(d, kLeft, d.y, inner(d), h + 2, LINE);
        box(d, kLeft + 2, d.y + (i ? 0 : 2), inner(d) - 4, h - (i ? 1 : 2), i ? PANEL : HEAD);
        if (!i) box(d, kLeft + 2, d.y + h - 2, inner(d) - 4, 2, tone(d));
        for (int c = 0; c < cols; x += w[c++]) text(d, x + side + 1, d.y + pad, w[c] - 2 * side, f[c], l, true);
        d.y += h;
        return h;
    };
    gap(d, 2);
    piece(d, 0, weigh(d, row[0]));
    draw(0, true);
    d.glue = true;
    for (int i = 1; i < n; i++) {
        ready(d);
        if (piece(d, i == 2 || i == n - 1 ? 12 : 8, weigh(d, row[i]), draw(0, false))) draw(0, true);   // 1 行だけを、前や次のページに残さない
        draw(i, true);
    }
    d.glue = false;
    d.y += 2;
    gap(d, 14);
}

static int number(Str &s) {   // 頭の数。なければ 0
    int n = 0;
    for (; s.p < s.end && *s.p >= '0' && *s.p <= '9' && n < 1000; s.p++) n = n * 10 + *s.p - '0';
    return n;
}
static void figure(Doc &d, Str s, const Str *point, int points) {   // % 絵の番号 | 題 | 説明。続く箇条書きも、絵の横（狭ければ下）に並べる
    ready(d);
    Str f[3];
    fields(s, f, 3);
    DocPicture &p = d.o->picture[number(f[0]) - 1];
    p.used = true;
    const Look words = {17, 27, MUTED, INK, false};
    auto beside = [&](float x, float y, float w, bool draw) {   // 題と説明と箇条書き。高さを返す
        float h = text(d, x, y, w, f[1], NAME, draw);
        h += text(d, x, y + h, w, f[2], words, draw);
        for (int i = 0; i < points; i++) {
            h += 5 * d.air;
            if (draw) box(d, x + 2, y + h + high(d, words) / 2 - 4, 7, 7, tone(d));
            h += text(d, x + 20, y + h, w - 20, point[i], words, draw);
        }
        return h;
    };
    const bool silent = beside(0, 0, 200, false) <= 0;
    const float all = bottom(d) - kTop, half = floorf(inner(d) * 0.58f), tw = inner(d) - half - 24;
    const float title = text(d, 0, 0, inner(d), f[1], NAME, false), under = title > 0 ? title + 8 : 0;
    const float k1 = fminf((half - 4) / p.w, (all * 0.86f - 4) / p.h), clear = 12 / (p.small * d.zoom),   // 絵の字が読める倍率
        k2 = fminf((inner(d) - 4) / p.w, fminf(all * 0.95f - under - 4, fmaxf(all * (silent ? 0.95f : 0.6f) - under - 4, clear * p.h)) / p.h);
    const bool side = !silent && d.width >= 600 && beside(0, 0, tw, false) < all * 0.9f && p.h > p.w * 0.3f && (k1 >= clear || k2 < k1 * 1.2f);   // 絵の字が小さくなりすぎるなら、横いっぱいに置く
    const float k = side ? k1 : fmaxf(fminf(k2, clear), k2 * fminf(1, 0.8f + (d.lead - 0.87f) * 1.5f)), ww = side ? half : inner(d), th = side ? beside(0, 0, tw, false) : under;
    const float wh = side ? fmaxf(p.h * k + 4, fminf(th, p.h * k * 1.3f)) : p.h * k + 4, h = side ? fmaxf(wh, th) : wh + th;
    int bytes = p.bytes + weigh(d, f[1]);
    if (side) for (int i = 0; i < points; i++) bytes += weigh(d, point[i]) + 20;
    gap(d, 4);
    piece(d, 0, bytes + (side ? weigh(d, f[2]) : 0), 0, true);
    const float wy = side ? d.y + (h - wh) / 2 : d.y;
    box(d, kLeft, wy, ww, wh, LINE);
    box(d, kLeft + 2, wy + 2, ww - 4, wh - 4, PANEL);
    const float px = kLeft + (ww - p.w * k) / 2, py = wy + (wh - p.h * k) / 2;
    put(d, "<defs><clipPath id=\"docwin%d\"><rect x=\"%.1f\" y=\"%.1f\" width=\"%.1f\" height=\"%.1f\"/></clipPath></defs>", d.windows, px, py, p.w * k, p.h * k);
    put(d, "<g clip-path=\"url(#docwin%d)\"><g %.*s transform=\"translate(%.3f %.3f) scale(%.5f)\">%.*s</g></g>", d.windows, (int)(p.body - 1 - p.tag), p.tag, px - p.x * k, py - p.y * k, k, (int)(p.end - p.body), p.body);
    if (d.page == d.want && d.windows < kPictures) d.window[d.windows++] = {(int)(&p - d.o->picture), k, px - p.x * k, py - p.y * k};
    if (side) beside(kLeft + half + 24, d.y + (h - th) / 2, tw, true);
    else text(d, kLeft, wy + wh + 8, inner(d), f[1], NAME, true);
    d.y += h;
    if (!side) {   // 説明は、絵と同じページに入らなければ次へ続く
        flow(d, f[2], kLeft, inner(d), words, 6, 0, [](float, bool, bool) {});
        for (int i = 0; i < points; i++) gap(d, 5), bullet(d, point[i], 2, words);
    }
    gap(d, 14);
}

static bool next_line(const char *&p, Str *s) {
    if (!*p) return false;
    const char *e = strchr(p, '\n');
    if (!e) e = p + strlen(p);
    *s = {skip(p, e), e};
    while (s->end > s->p && (s->end[-1] == ' ' || s->end[-1] == '\r')) s->end--;
    p = *e ? e + 1 : e;
    return true;
}
static bool starts(Str s, const char *head) { const size_t n = strlen(head); return (size_t)(s.end - s.p) >= n && memcmp(s.p, head, n) == 0; }
static char kind(Str s) {   // 行の種類
    if (s.p == s.end) return ' ';
    if (starts(s, "---")) return '_';
    if (starts(s, "## ")) return '2';
    for (const char *k = "#=@:!>-~%"; *k; k++) if (*s.p == *k && s.end - s.p > 1 && s.p[1] == ' ') return *k;
    if (*s.p == '|') return '|';
    const char *q = s.p;
    while (q < s.end && *q >= '0' && *q <= '9') q++;
    return q > s.p && s.end - q > 1 && q[0] == '.' && q[1] == ' ' ? '1' : 'p';
}

static void layout(Doc &d, int want) {   // want ページ目を out に書く。0 なら、かたまりを測るだけ
    const char *p = d.o->text;
    d.want = want;
    d.page = d.chapter = d.step = d.n = 0;
    d.len = 0;
    d.space = d.skipped = 0;
    d.glue = d.wish = d.turned = false;
    d.title = {};
    d.windows = 0;
    start_page(d);
    char was = ' ';
    int items = 0;   // 続いている箇条書きの数
    Str s;
    while (next_line(p, &s) && (!want || d.page <= want)) {
        const char k = kind(s);
        if (k == ' ') continue;
        if (k != '1') d.step = 0;
        if (was == '-' && k != '-') gap(d, 6);
        Str body = {k == '1' ? strchr(s.p, '.') + 1 : k == 'p' || k == '|' ? s.p : s.p + (k == '2' ? 2 : 1), s.end};
        body.p = skip(body.p, body.end);
        if (k == '=' || k == ':' || k == '|' || k == '%') {   // 続く同じ種類の行（絵のあとは箇条書き）を、まとめて並べる
            static constexpr int kRows = 40;
            Str row[kRows];
            int n = 0;
            const char *ahead = p, with = k == '%' ? '-' : k;
            for (Str t = body;;) {
                if (n < kRows && !(k == '|' && strspn(t.p, "|-: ") >= (size_t)(t.end - t.p))) row[n++] = t;   // |---| の行は飛ばす
                p = ahead;
                if (!next_line(ahead, &t) || kind(t) != with) break;
                if (k != '|') t.p = skip(t.p + 1, t.end);
            }
            if (n) k == '%' ? figure(d, row[0], row + 1, n - 1) : k == '|' ? table(d, row, n) : grid(d, row, n, k == '=');
        } else if (k == '#') cover(d, body);
        else if (k == '2') chapter(d, body);
        else if (k == '@') event(d, body, was == '@');
        else if (k == '1') step(d, body, was == '1');
        else if (k == '!' || k == '>') boxed(d, body, k == '!');
        else if (k == '-') {   // 1 個だけが、前や次のページに残るのは避ける
            const char *ahead = p;
            Str t;
            bullet(d, body, !items ? 0 : items == 1 ? 14 : next_line(ahead, &t) && kind(t) == '-' ? 2 : 8);
        }
        else if (k == '_') d.wish = true;
        else paragraph(d, body, k == '~' ? NOTE : BODY);
        items = k == '-' ? items + 1 : 0;
        was = k;
    }
    for (int i = 0; i < kPictures && (!want || d.page <= want); i++) {   // 文に「% 番号」がない絵は、最後に出す
        char no[8];
        if (d.o->picture[i].tag && !d.o->picture[i].used) figure(d, {no, no + snprintf(no, sizeof no, "%d", i + 1)}, nullptr, 0), d.o->picture[i].used = false;
    }
    if (!want && d.n && d.n <= kPieces) d.o->piece[d.n - 1].end[d.fit] = d.y;
    put(d, "</svg>");
}

static bool set_picture(DocPicture &p, const char *svg, size_t n) {   // <svg …>…</svg> を、タグの中の属性と中身に分ける
    const char *end = svg + n, *tag = strstr(svg, "<svg"), *body = tag ? tag_end(tag) : nullptr;
    if (!body || body[-1] == '/') return false;
    p.tag = tag + 4, p.body = body + 1, p.end = end;
    for (const char *q = p.body; (q = strstr(q, "</svg>")); q++) p.end = q;
    p.x = p.y = 0, p.w = 800, p.h = 480, p.small = 99;
    float v[4];
    if (view_box(tag, v)) p.x = v[0], p.y = v[1], p.w = v[2], p.h = v[3];
    if (strstr(p.body, "<text")) p.small = 16;
    bool first = true;
    for (const char *q = svg; (q = strstr(q, "font-size")) && q < p.end;) {
        q += 9;
        const float size = strtof(q + strspn(q, "=:\"' "), nullptr);
        if (size > 0) p.small = first ? size : fminf(p.small, size), first = false;
    }
    return true;
}
static bool same_ids(const DocPicture &a, const DocPicture &b) {   // 同じ id があると、同じページには置けない
    for (const char *p = a.tag; (p = strstr(p, " id=")) && p < a.end; p += 5) {
        const size_t len = p[4] && p[5] ? 5 + strcspn(p + 5, "\"'") : 5;
        for (const char *q = b.tag; (q = strstr(q, " id=")) && q < b.end; q += 5) if (strncmp(p, q, len + 1) == 0) return true;
    }
    return false;
}
static bool read_pictures(DocWork &o, js_val list, const Palette &look, Drawing &work, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *svg, char *why, size_t n) {
    size_t used = 0;
    int i = 0;
    size_t nodes = 0, tracks = 0, paths = 0;
    o.most = 2;
    js_iter it = js_iter_begin(list);
    for (js_val v; js_next(&it, nullptr, &v); i++) {
        if (i == kPictures) return snprintf(why, n, "pictures は %d 枚まで。", kPictures), false;
        char *at = o.pictures + used, reason[160] = "svg がないか、長すぎる。";
        DocPicture &p = o.picture[i];
        const int32_t len = used < sizeof o.pictures ? js_str(js_get(v, "svg"), at, sizeof o.pictures - used) : 0;
        bool ok = len > 0 && used + (size_t)len < sizeof o.pictures && (size_t)len < kSvgMax * 3 / 4;
        if (ok) {   // 1 枚だけで変換して、だめなら、どの絵かを言う
            swap_signs(at);
            strcpy(svg, at);
            ok = drawing_svg(work, svg, look, font, ir, ir_cap < IR_MAX_BUFFER_BYTES ? ir_cap : IR_MAX_BUFFER_BYTES, reason, sizeof reason);
            if (ok && !set_picture(p, at, strlen(at))) ok = false, snprintf(reason, sizeof reason, "svg を読めない。");
        }
        if (!ok) return snprintf(why, n, "%d 枚目の絵: %s", i + 1, reason), false;
        p.bytes = (int)work.svg.out_len;
        nodes += work.motion.node_count, tracks += work.motion.track_count, paths += work.motion.motion_path_count;
        const bool many = nodes > SVG_ANIM_MAX_NODES || tracks > SVG_ANIM_MAX_TRACKS || paths > SVG_ANIM_MAX_MOTION_PATHS;
        for (int k = 0; k < i; k++) if (many || same_ids(o.picture[k], p)) o.most = 1;
        used += (size_t)len + 1;
    }
    const char *q = o.text;
    for (Str s; next_line(q, &s);) {
        if (kind(s) != '%') continue;
        s.p = skip(s.p + 1, s.end);
        const int no = number(s);
        if (no < 1 || no > i) return snprintf(why, n, "「%% %d」の絵がない。pictures は %d 枚。", no, i), false;
        if (o.picture[no - 1].used) return snprintf(why, n, "「%% %d」が 2 回ある。", no), false;
        o.picture[no - 1].used = true;
    }
    return true;
}

// 字の大きさの倍率をいくつか試し、空きの少ない分け方になるものを選ぶ。測った結果は、選んだ倍率のものが o.piece に残る
static bool choose(Doc &d, int w, int h, int *pages) {
    static const float SIZES[] = {1, 1.07f, 1.14f, 0.97f, 0.94f, 0.88f, 1.2f, 0.8f, 0.7f};
    const float unit = fmaxf(0.8f, sqrtf((float)w * h) / 620);   // 画面の広さに合わせる（800×480 で 1）。小さな画面では、読める大きさより縮めない
    float best = INFINITY, size = 0;
    auto measure_at = [&](float m) {
        d.zoom = unit * m, d.width = w / d.zoom, d.height = h / d.zoom;
        for (d.fit = 0; d.fit < kFits; d.fit++) d.lead = lead(d.fit - 1.f), d.air = air(d.fit - 1.f), d.pad = padding(d.fit - 1.f), layout(d, 0);
        if (!d.n || d.n > kPieces) return (float)INFINITY;
        return plan_pages(d.o->piece, d.n, bottom(d) - kTop, kIrPage, d.o->most, d.o->plan, d.o->page, kPages, pages);
    };
    for (const float m : SIZES) {
        if (m < 0.85f ? best < kNever * 100 : unit * m < 0.79f) continue;   // 最後の 2 つは、ほかでは入らないときだけ
        const float cost = measure_at(m) + (m < 1 ? 80 : 25) * fabsf(m - 1) + (*pages > kPages ? kNever : 0);
        if (cost < best) best = cost, size = m;
    }
    return size > 0 && measure_at(size) < kNever * 100;
}

bool doc_read(Deck &k, DocWork &o, js_val input, int w, int h, Drawing &work, svg_ttf_font_t *font, uint8_t *ir, size_t ir_cap, char *svg, char *why, size_t n) {
    k.pages = 0;
    k.say[0] = '\0';
    if (!font) return snprintf(why, n, "字のフォントがないので、文書は出せない。"), false;
    const int32_t len = js_str(js_get(input, "text"), o.text, sizeof o.text);
    if (len >= (int32_t)sizeof o.text) return snprintf(why, n, "text が長すぎる。"), false;
    if (len <= 0 || strspn(o.text, " \n\r\t") == strlen(o.text)) return snprintf(why, n, "text がない。"), false;
    swap_signs(o.text);
    memset(o.picture, 0, sizeof o.picture);
    memset(o.line, 0, sizeof o.line);   // 前の文書の行が残っている
    if (!read_pictures(o, js_get(input, "pictures"), palette_of(input), work, font, ir, ir_cap, svg, why, n)) return false;
    Doc d = {};
    d.o = &o;
    d.font = font;
    d.out = svg;
    if (!choose(d, w, h, &d.pages)) return d.n > kPieces ? snprintf(why, n, "文書が長すぎる。文を減らす。") : d.n ? snprintf(why, n, "1 ページに収まらないかたまりがある。文か表を短く分ける。") : snprintf(why, n, "text がない。"), false;
    size_t used = 0;
    for (int p = 1, tries = 0; p <= d.pages;) {
        if (d.pages > kPages) return snprintf(why, n, "文書が長すぎる。%d ページになった（%d ページまで）。", d.pages, kPages), false;
        layout(d, p);
        const size_t left = ir_cap - used;
        const bool fits = d.len < kSvgMax - kPaint && drawing_svg(work, svg, palette_of(input), font, ir + used, left < IR_MAX_BUFFER_BYTES ? left : IR_MAX_BUFFER_BYTES, why, n);
        if (!fits) {   // IR が見積もりより大きかった。このページのかたまりを重く見て、分け直す
            if (d.len < kSvgMax - kPaint && work.svg.last_error != SVG_ERR_IR_OVERFLOW) return false;
            if (left < IR_MAX_BUFFER_BYTES || ++tries > 12) return snprintf(why, n, "文書が長すぎる。文を減らす。"), false;
            const int last = p < d.pages ? o.page[p].first : d.n;
            for (int i = o.page[p - 1].first; i < last; i++) o.piece[i].bytes += o.piece[i].bytes / 4;
            plan_pages(o.piece, d.n, bottom(d) - kTop, kIrPage, o.most, o.plan, o.page, kPages, &d.pages);
            p = 1, used = 0;
            continue;
        }
        DrawPage &page = k.page[p++ - 1];
        if (!drawing_page(work, left, &page)) return snprintf(why, n, "文書が長すぎる。文を減らす。"), false;
        used += (page.size + 15) & ~(size_t)15;
        if (used > ir_cap) used = ir_cap;
    }
    return why[0] = '\0', k.pages = d.pages, true;
}
