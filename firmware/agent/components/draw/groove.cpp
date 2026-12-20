#include "groove.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void groove_weights(int mood, int energy, float w[kLoops]) {
    static const int8_t kPick[4][3] = {{1, 3, 5}, {0, 2, 4}, {0, 3, 5}, {1, 3, 4}};   // mood ごとのドラム・ベース・鍵盤（bridge.py と同じ）
    for (int k = 0; k < kLoops; k++) w[k] = 0;
    if (mood < 0 || mood >= kGrooveStop) return;
    if (energy < 1) energy = 1;
    if (energy > 3) energy = 3;
    for (int i = 3 - energy; i < 3; i++) w[kPick[mood][i]] = .44f;   // 1 は鍵盤だけ、2 でベース、3 でドラムも
}

void groove_start(Groove &g, int mood, int energy) {
    g = {};
    g.mood = mood, g.energy = energy, g.at = -1;
    groove_weights(mood, energy, g.w);
}

int groove_cue(Groove &g, int mood, int energy) {
    g.next_mood = mood, g.next_energy = energy;
    return g.at = (g.idx + kBarFrames - 1) / kBarFrames * kBarFrames;
}

void groove_frame(Groove &g, const int16_t *const loop[kLoops], int16_t out[kLoopFrame]) {
    float was[kLoops];
    memcpy(was, g.w, sizeof was);
    if (g.at >= 0 && g.idx >= g.at) {
        g.mood = g.next_mood, g.energy = g.next_energy, g.at = -1;
        groove_weights(g.mood, g.energy, g.w);
    }
    for (int i = 0; i < kLoopFrame; i++) {
        const float fade = (float)(kLoopFrame - 1 - i) / (kLoopFrame - 1);   // 替わり目の 20 ms だけ、前の重みを 1 から 0 へ
        float y = 0;
        for (int k = 0; k < kLoops; k++) {
            const float w = g.w[k] + (was[k] - g.w[k]) * fade;
            if (w != 0) y += w * loop[k][i];
        }
        out[i] = (int16_t)(y > 32767 ? 32767 : y < -32767 ? -32767 : y);
    }
    g.idx++;
}

static size_t put(char *out, size_t n, size_t at, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static size_t put(char *out, size_t n, size_t at, const char *fmt, ...) {   // 入らなければ n を返し、そのあとは何も書かない
    if (at >= n) return n;
    va_list a;
    va_start(a, fmt);
    const int w = vsnprintf(out + at, n - at, fmt, a);
    va_end(a);
    return w < 0 || (size_t)w >= n - at ? n : at + (size_t)w;
}

size_t groove_svg(int mood, int energy, const char *title, char *out, size_t n) {
    static const char *const kColor[5][3] = {{"#fe552d", "#191515", "#fff1c3"}, {"#cee4d6", "#0e3439", "#fa6831"}, {"#ffe343", "#181531", "#e94770"},
                                             {"#231947", "#ede6ff", "#7fb4ff"}, {"#202027", "#eeeef2", "#939399"}};
    static const char *const kLabel[5] = {"FUNK", "CHILL", "POP", "DREAM", "PAUSE"};
    if (mood < 0 || mood > kGrooveStop) mood = kGrooveStop;
    const bool on = mood != kGrooveStop;
    if (!on) energy = 0;
    const char *paper = kColor[mood][0], *ink = kColor[mood][1], *accent = kColor[mood][2];
    float width = 0;   // 半角は 0.69 字分（scene.mjs と同じ）
    for (const unsigned char *p = (const unsigned char *)title; *p; p++)
        if ((*p & 0xc0) != 0x80) width += *p >= 32 && *p < 127 ? .69f : 1;
    int size = width > 0 ? (int)(675 / width) : 179;
    if (size > 179) size = 179;
    size_t at = put(out, n, 0, "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 800 480'><rect width='800' height='480' fill='%s'/>", paper);
    at = put(out, n, at, "<text x='40' y='54' font-size='24' fill='%s'>MOSAICO   /   PRODUCER</text>"
                         "<text x='760' y='54' font-size='24' fill='%s' text-anchor='end'>%s    120 BPM</text><rect x='40' y='76' width='720' height='3' fill='%s'/>",
             ink, ink, kLabel[mood], ink);
    // 題名は拍ごとに中心 (400, 218) から少しふくらむ。1 拍目が強い（tick() の 0.017 と 0.008 を energy 倍）
    at = put(out, n, at, "<g transform='translate(400 218)'><g>");
    if (on) {
        const float a = 1 + energy * .017f, b = 1 + energy * .008f;
        at = put(out, n, at, "<animateTransform attributeName='transform' type='scale' dur='2s' repeatCount='indefinite' keyTimes='0;.1;.25;.35;.5;.6;.75;.85;1' "
                             "values='%.4f;1;%.4f;1;%.4f;1;%.4f;1;1'/>", a, b, b, b);
    }
    at = put(out, n, at, "<g transform='translate(-400 -218)'><text x='400' y='%d' font-size='%d' fill='%s' text-anchor='middle' font-weight='bold'>", 218 + size * 36 / 100, size, ink);
    for (const char *p = title; *p; p++) {   // ' と " と \ は文字の参照にする（属性と JSON の文字列を壊さない）
        const char *ref = *p == '&' ? "&amp;" : *p == '<' ? "&lt;" : *p == '>' ? "&gt;" : *p == '\'' ? "&#39;" : *p == '"' ? "&#34;" : *p == '\\' ? "&#92;" : nullptr;
        at = ref ? put(out, n, at, "%s", ref) : put(out, n, at, "%c", *p);
    }
    at = put(out, n, at, "</text></g></g></g>");
    for (int i = 0; i < 16; i++) at = put(out, n, at, "<rect x='%d' y='359' width='38' height='%d' fill='%s'/>", 40 + i * 45, i % 4 ? 6 : 14, ink);
    // 今の拍の印。小節の中を 45 ずつ、小節ごとに 180 ずつ進む（どちらも飛び飛び）
    at = put(out, n, at, "<g>");
    if (on) at = put(out, n, at, "<animateTransform attributeName='transform' type='translate' calcMode='discrete' dur='8s' repeatCount='indefinite' values='0 0;180 0;360 0;540 0'/>");
    at = put(out, n, at, "<g>");
    if (on) at = put(out, n, at, "<animateTransform attributeName='transform' type='translate' calcMode='discrete' dur='2s' repeatCount='indefinite' values='0 0;45 0;90 0;135 0'/>");
    at = put(out, n, at, "<rect x='40' y='337' width='38' height='15' fill='%s'/></g></g>", accent);
    at = put(out, n, at, "<text x='40' y='430' font-size='22' fill='%s'>TAP  /  テキスト入力</text><text x='625' y='430' font-size='21' fill='%s' text-anchor='end'>MIX</text>", ink, ink);
    for (int i = 0; i < 3; i++) at = put(out, n, at, "<rect x='%d' y='%d' width='17' height='%d' fill='%s'/>", 648 + i * 26, 415 - i * 6, 16 + i * 6, i < energy ? ink : accent);
    at = put(out, n, at, "</svg>");
    return at >= n ? 0 : at;
}
