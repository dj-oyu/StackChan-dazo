// 漫符（汗・怒りマーク・ハート・照れ線・ぐるぐる・Zzz・音符）。どれも頭と一緒に回る平らな形で、半透明の色 1 つで塗る。
// 頭の座標は face3d.cpp と同じ（右・下・手前が正、頭の幅は ±112、高さは ±84、顔の一番前は z = 78）。
// 半透明は、あとから足したものが上に重なるので、縁取り → 中身 → 光の順に足す
#include "marks.h"
#include <math.h>

static constexpr float kPi = 3.14159265f;
static FaceMark s_mark;
static float s_out, s_z;   // 頭の外に浮かせる漫符の、頭の中心からの倍率（位置も大きさも）と奥行き（フードの外の手前に出す）
static float s_t, s_fade;   // 今の漫符を出してからの秒数と、出てくる・消える濃さ（0..1）

static Vec at(float x, float y) { return {x, y, s_z}; }
static int put(Vec p, float alpha) { return raster_put({p.x * s_out, p.y * s_out, p.z}, alpha); }

// 中心 c のまわりの n 点の多角形を、扇に塗る。pts は中心からのずれ
static void fan(Vec c, const float (*pts)[2], int n, float k, int mat, float alpha) {
    const int mid = put(c, alpha);
    int first = -1, prev = -1;
    for (int i = 0; i < n; i++) {
        const int v = put({c.x + pts[i][0] * k, c.y + pts[i][1] * k, c.z}, alpha);
        if (prev >= 0) raster_tri(mid, prev, v, mat, true);
        else first = v;
        prev = v;
    }
    raster_tri(mid, prev, first, mat, true);
}

// 点の列 p（n 点）に沿った太さ w の線。両端は細くする（taper）
static void stroke(const Vec *p, int n, float w, bool taper, int mat, float alpha) {
    int a = -1, b = -1;
    for (int i = 0; i < n; i++) {
        const Vec &q = p[i], &u = p[i ? i - 1 : 0], &v = p[i + 1 < n ? i + 1 : n - 1];
        float dx = v.x - u.x, dy = v.y - u.y, len = sqrtf(dx * dx + dy * dy);
        if (len < 1e-4f) len = 1;
        const float s = n > 1 && taper ? 0.35f + 0.65f * sinf(kPi * i / (n - 1)) : 1, hx = -dy / len * w * 0.5f * s, hy = dx / len * w * 0.5f * s;
        const int c = put({q.x + hx, q.y + hy, q.z}, alpha), d = put({q.x - hx, q.y - hy, q.z}, alpha);
        if (a >= 0) raster_tri(a, c, d, mat, true), raster_tri(a, d, b, mat, true);
        a = c, b = d;
    }
}

// 汗: しずく形。先を上に向け、ゆっくり下へ流れては戻る
static void sweat(float t, float alpha) {
    static constexpr int kN = 18;
    float drop[kN][2], line[kN][2], shine[8][2];
    for (int i = 0; i < kN; i++) {
        const float a = 2 * kPi * i / kN, x = sinf(a) * sinf(a * 0.5f), y = -cosf(a);   // a = 0 が先
        drop[i][0] = x * 14, drop[i][1] = y * 19;
        line[i][0] = x * 17, line[i][1] = y * 22 - 0.5f;
    }
    for (int i = 0; i < 8; i++) shine[i][0] = cosf(2 * kPi * i / 8) * 2.6f, shine[i][1] = sinf(2 * kPi * i / 8) * 4.5f;
    const float slide = fmodf(t, 2.4f) / 2.4f, fade = alpha * fminf(1, (1 - slide) * 4);
    const Vec c = at(104, -40 + slide * 16);
    fan(c, line, kN, 1, B_LINE, 255 * fade);
    fan(c, drop, kN, 1, B_SWEAT, 255 * fade);
    fan({c.x - 5, c.y + 6, c.z}, shine, 8, 1, B_SHINE, 230 * fade);
}

// 怒りマーク: 中心へ角を向けた 4 本の曲がった線。脈打つ
static void anger(float t, float alpha) {
    const float beat = 1 + 0.14f * fmaxf(0, sinf(t * 9)), g = 3.2f * beat, r = 17 * beat;
    const Vec c = at(-100, -70);
    for (int q = 0; q < 4; q++) {
        const float sx = q & 1 ? 1 : -1, sy = q & 2 ? 1 : -1;
        Vec p[9];
        for (int i = 0; i < 9; i++) {   // (g, r) から (r, g) へ、角 (g, g) の近くを通る曲線
            const float s = i / 8.0f, a = (1 - s) * (1 - s), b = 2 * s * (1 - s), d = s * s;
            p[i] = {c.x + sx * (a * g + b * g + d * r), c.y + sy * (a * r + b * g + d * g), c.z};
        }
        stroke(p, 9, 5.5f, true, B_RED, 255 * alpha);
    }
}

// ハート: 頭の右上から、2 つが少しずつずれて浮かんで消える
static void heart(float t, float alpha) {
    static constexpr int kN = 24;
    float pts[kN][2], shine[6][2];
    for (int i = 0; i < kN; i++) {
        const float a = 2 * kPi * i / kN, s = sinf(a);
        pts[i][0] = 16 * s * s * s / 16, pts[i][1] = -(13 * cosf(a) - 5 * cosf(2 * a) - 2 * cosf(3 * a) - cosf(4 * a)) / 16;
    }
    for (int i = 0; i < 6; i++) shine[i][0] = cosf(2 * kPi * i / 6) * 0.13f, shine[i][1] = sinf(2 * kPi * i / 6) * 0.09f;
    for (int h = 0; h < 2; h++) {
        const float life = fmodf(t + h * 0.9f, 1.8f) / 1.8f, fade = alpha * fminf(1, fminf(life * 5, (1 - life) * 3));
        const float k = (h ? 11 : 15) * (0.8f + 0.25f * life);
        const Vec c = at((h ? 84 : 102) + 4 * sinf(life * 2 * kPi), (h ? -70 : -88) - life * 26);
        fan(c, pts, kN, k, B_HEART, 255 * fade);
        fan({c.x - 0.38f * k, c.y - 0.38f * k, c.z}, shine, 6, k, B_SHINE, 200 * fade);
    }
}

// 照れ線: 両方の頬に、斜めの短い線を 3 本ずつ。face3d.cpp の頬の赤み（draw_blush）の上に貼る
static void shy(float alpha) {
    s_out = 1;   // 顔に貼るので、広げない
    for (int side = -1; side <= 1; side += 2)
        for (int i = 0; i < 3; i++) {
            const float x = side * 76 + (i - 1) * 10;
            Vec p[2] = {face_surface(x + 3, 21, 2.5f), face_surface(x - 3, 35, 2.5f)};
            stroke(p, 2, 2.6f, false, B_RED, 220 * alpha);
        }
}

// ぐるぐる: 頭の左上で回るうず巻き
static void dizzy(float t, float alpha) {
    static constexpr int kN = 28;
    Vec p[kN];
    const Vec c = at(-96, -88);
    for (int i = 0; i < kN; i++) {
        const float s = i / (kN - 1.0f), a = s * 2.3f * 2 * kPi + t * 6, r = 2.5f + 17 * s;
        p[i] = {c.x + cosf(a) * r, c.y + sinf(a) * r * 0.8f, c.z};
    }
    stroke(p, kN, 3.6f, false, B_SWEAT, 255 * alpha);
}

// Zzz: 右上へ大きくなりながら浮かぶ Z を 3 つ
static void sleep(float t, float alpha) {
    for (int z = 0; z < 3; z++) {
        const float life = fmodf(t + z * 0.8f, 2.4f) / 2.4f, fade = alpha * fminf(1, fminf(life * 6, (1 - life) * 3));
        const float k = 4 + 7 * life, w = 0.28f * k + 1;
        const Vec c = at(80 + life * 52, -62 - life * 78);
        Vec top[2] = {{c.x - k, c.y - k, c.z}, {c.x + k, c.y - k, c.z}}, mid[2] = {{c.x + k - w * 0.4f, c.y - k + w * 0.5f, c.z}, {c.x - k + w * 0.4f, c.y + k - w * 0.5f, c.z}},
            low[2] = {{c.x - k, c.y + k, c.z}, {c.x + k, c.y + k, c.z}};   // Z は 3 本の線
        stroke(top, 2, w, false, B_SHINE, 235 * fade);
        stroke(mid, 2, w, false, B_SHINE, 235 * fade);
        stroke(low, 2, w, false, B_SHINE, 235 * fade);
    }
}

// 音符: 右上で左右に揺れながら浮かぶ八分音符
static void note(float t, float alpha) {
    float head[10][2];
    for (int i = 0; i < 10; i++) {   // 少し傾いただ円
        const float a = 2 * kPi * i / 10, x = cosf(a) * 7.5f, y = sinf(a) * 5.2f;
        head[i][0] = x * 0.94f + y * 0.34f, head[i][1] = -x * 0.34f + y * 0.94f;
    }
    const float life = fmodf(t, 2) / 2, fade = alpha * fminf(1, fminf(life * 5, (1 - life) * 3));
    const Vec c = at(96 + 6 * sinf(life * 2 * kPi), -60 - life * 30);
    Vec stem[2] = {{c.x + 6.2f, c.y - 1, c.z}, {c.x + 6.2f, c.y - 32, c.z}};
    Vec flag[4] = {{c.x + 6.2f, c.y - 32, c.z}, {c.x + 13, c.y - 25, c.z}, {c.x + 17, c.y - 18, c.z}, {c.x + 13, c.y - 9, c.z}};
    stroke(flag, 4, 3.6f, false, B_SHINE, 240 * fade);
    stroke(stem, 2, 3.2f, false, B_SHINE, 240 * fade);
    fan(c, head, 10, 1, B_SHINE, 240 * fade);
}

void marks_draw(FaceMark mark, float dt, bool hood) {
    s_out = hood ? 1.3f : 1, s_z = hood ? 150 : 84;   // 顔の一番前（z = 78）とフードより手前
    // 替わるときは、前の漫符を 0.15 秒で消してから、新しいものを 0.25 秒で出す
    if (mark != s_mark && s_fade > 0 && s_mark != MARK_NONE) s_fade = fmaxf(0, s_fade - dt / 0.15f);
    else if (mark != s_mark) s_mark = mark, s_t = 0;
    else s_fade = fminf(1, s_fade + dt / 0.25f);
    s_t = fmodf(s_t + dt, 7.2f);   // どの動きの周期でも割り切れる長さ
    if (s_fade <= 0) return;
    switch (s_mark) {
    case MARK_SWEAT: sweat(s_t, s_fade); break;
    case MARK_ANGER: anger(s_t, s_fade); break;
    case MARK_HEART: heart(s_t, s_fade); break;
    case MARK_SHY: shy(s_fade); break;
    case MARK_DIZZY: dizzy(s_t, s_fade); break;
    case MARK_SLEEP: sleep(s_t, s_fade); break;
    case MARK_NOTE: note(s_t, s_fade); break;
    default: break;
    }
}

// ---------- 充電の印（頭の電池の目盛りに重ねる） ----------
static FaceCharge s_charge;
static float s_ct, s_cfade;

// 中心 c から全部の角が見える 6 角形を、暗い縁取りと中身で塗る。縁取りの外側は、幅 edge でぼかす
static void badge(Vec c, const float (*pts)[2], float k, float border, float edge, int mat, float alpha) {
    static constexpr int kN = 6;
    int in[kN], mid[kN], out[kN], line[kN];
    for (int i = 0; i < kN; i++) {
        const float *p = pts[i], *u = pts[(i + kN - 1) % kN], *v = pts[(i + 1) % kN];
        float ax = p[0] - u[0], ay = p[1] - u[1], bx = v[0] - p[0], by = v[1] - p[1];
        const float a = 1 / sqrtf(ax * ax + ay * ay), b = 1 / sqrtf(bx * bx + by * by);
        const float nx = ay * a + by * b, ny = -ax * a - bx * b, m = fminf(2 / (nx * nx + ny * ny), 1.1f);   // 角の二等分線の向き。とがった角は伸ばしすぎない
        auto at = [&](float d, float w) { return raster_put({c.x + p[0] * k + nx * m * d, c.y + p[1] * k + ny * m * d, c.z}, w); };
        in[i] = at(0, alpha), line[i] = at(0, alpha), mid[i] = at(border, alpha), out[i] = at(border + edge, 0);
    }
    for (int i = 0; i < kN; i++) {
        const int j = (i + 1) % kN;
        raster_tri(line[i], mid[i], mid[j], B_LINE, true), raster_tri(line[i], mid[j], line[j], B_LINE, true);
        raster_tri(mid[i], out[i], out[j], B_LINE, true), raster_tri(mid[i], out[j], mid[j], B_LINE, true);
    }
    const int o = raster_put(c, alpha);
    for (int i = 0; i < kN; i++) raster_tri(o, in[i], in[(i + 1) % kN], mat, true);
}

void charge_draw(FaceCharge charge, float dt, float edge) {
    static constexpr float kBolt[6][2] = {{3, -14}, {1.2f, -2.5f}, {8, -2.5f}, {-3, 14}, {-1.2f, 2.5f}, {-8, 2.5f}};
    static constexpr float kCheck[6][2] = {{8, -10.5f}, {11.5f, -7}, {-3, 7.5f}, {-11, -0.5f}, {-7.5f, -4}, {-3, 0.5f}};
    if (charge != s_charge && s_cfade > 0 && s_charge != CHARGE_NONE) s_cfade = fmaxf(0, s_cfade - dt / 0.15f);
    else if (charge != s_charge) s_charge = charge, s_ct = 0;
    else s_cfade = fminf(1, s_cfade + dt / 0.25f);
    s_ct = fmodf(s_ct + dt, 1.6f);
    if (s_cfade <= 0 || s_charge == CHARGE_NONE) return;
    const Vec c = {-7, -97, 20};   // 目盛りの真ん中（face3d_data.cpp の v_level1〜4）の、少し手前
    if (s_charge == CHARGE_ON) badge(c, kBolt, 1 + 0.07f * sinf(s_ct / 1.6f * 2 * kPi), 2, edge, B_BOLT, 255 * s_cfade);   // ゆっくり脈打つ
    else badge(c, kCheck, 1, 2, edge, B_SHINE, 255 * s_cfade);
}

void marks_reset() { s_mark = MARK_NONE, s_t = s_fade = 0, s_charge = CHARGE_NONE, s_ct = s_cfade = 0; }
