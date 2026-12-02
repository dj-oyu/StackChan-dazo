#include "raster.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static constexpr int kMaxVerts = 1850, kMaxTris = 2050, kMaxTexVerts = 560;
static constexpr float kEye = 620;            // カメラまでの距離（小さいほど遠近が強い）
static constexpr float kCx = 160, kCy = 134;  // 頭の中心の画面での位置

// 計算した頂点。8 バイトの固定小数点で持つ
struct Vert { int16_t x, y, z, u; };   // 画面座標と奥行き（大きいほど手前）は 1/32 画素、u は 64 倍
struct Point { float x, y, v[4]; };    // 塗るときに浮動小数点に戻したもの。v は z, u, s, t（球の絵を使うものは z, 横, 縦）
struct Tri { uint16_t a, b, c, mat; };
struct Rows { uint8_t top, bottom; };  // 三角形がかかる行（両端を含む）

// 大きい 2 つは malloc で取る（実機では PSRAM に置かれる）。三角形は、不透明のものを前から、半透明のものを後ろから入れる
static Vert *s_v;
static Tri *s_t;
static Rows *s_rows;                           // 帯ごとに全部調べるので、三角形と分けて詰める。三角形の領域の後ろに置く
static const TexPos *s_tex[kMaxTexVerts];      // 頂点ごとの絵の位置
static int s_nv, s_nt, s_nb;
static bool s_full, s_body;
static int16_t s_z[kFaceBandRows * kFaceW];

static float s_r[9], s_scale, s_y;
static Vec s_light, s_half;                    // 頭の座標系での光と、反射を見る向き

// ---------- 色 ----------
static uint16_t s_ramp[RAMPS][256], s_cloth[9][32], s_face[32][32], s_body_color[256], s_flat[MATS], s_bg[256];
static uint8_t s_dim[2][256];                  // 今の暗さでの値（0〜255 を引く）: [0] 暗くなる色、[1] 光って残る色

static inline int clampi(int v, int hi) { return v < 0 ? 0 : v > hi ? hi : v; }
static uint16_t rgb(int r, int g, int b) { return (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3); }

static uint16_t dim(int r, int g, int b, int glow) { return rgb(s_dim[glow][r], s_dim[glow][g], s_dim[glow][b]); }

// 光を足す。明るい所も白く飛びにくい。どちらも 0〜255
static inline int screen(int a, int b) { return a + b - ((a * b + 128) >> 8); }
static float smooth(float x) { x = clamp(x, 0, 1); return x * x * (3 - 2 * x); }

struct Rgb { uint8_t r, g, b; };
static Rgb ramp_at(const Ramp &p, int i) {
    const Stop *s = p.stops;
    while (i > s[1].at) s++;
    int n = s[1].at - s[0].at, k = i - s[0].at;
    auto mix = [&](int a, int b) { return (uint8_t)(a + (b - a) * k / n); };
    return {mix(s[0].r, s[1].r), mix(s[0].g, s[1].g), mix(s[0].b, s[1].b)};
}

static void ramp(uint16_t *out, const Ramp &p) {
    for (int i = 0; i < 256; i++) {
        Rgb c = ramp_at(p, i);
        out[i] = dim(c.r, c.g, c.b, p.glow);
    }
}

// ---------- 球の絵（64 番） ----------
// 光を当てた球の絵から、画面から見た法線の向きで色を引く。頭と電池に使う。光は画面に固定なので、明るい元の絵は 1 回だけ作る
static constexpr int kCapSize = 32, kCaps = 4;
static constexpr uint8_t kCapMat[kCaps] = {SKIN, IVORY, BRONZE, STEEL};
typedef uint16_t CapRow[kCapSize];
typedef Rgb CapRgb[kCapSize][kCapSize];
static CapRgb *s_cap_rgb;                      // 明るい元の絵
static CapRow *s_cap[RAMPS];                   // 今の暗さの絵 [法線の y][法線の x]。球の絵を使わない素材は nullptr

static void cap_make(CapRgb &out, int mat) {
    const float n = 1 / sqrtf(0.45f * 0.45f + 0.72f * 0.72f + 0.62f * 0.62f), lx = -0.45f * n, ly = -0.72f * n, lz = 0.62f * n;   // raster_begin と同じ光
    const float h = 1 / sqrtf(2 + 2 * lz), back = 1 / sqrtf(lx * lx + ly * ly);
    for (int j = 0; j < kCapSize; j++)
        for (int i = 0; i < kCapSize; i++) {
            float x = (i + 0.5f) * (2.0f / kCapSize) - 1, y = (j + 0.5f) * (2.0f / kCapSize) - 1, r = sqrtf(x * x + y * y);
            if (r > 1) { x /= r; y /= r; r = 1; }
            const float z = sqrtf(fmaxf(0, 1 - r * r)), d = x * lx + y * ly + z * lz, side = (y * ly - x * lx) * back;   // side は、主な光と左右が反対の右上で 1
            float s = (d + z) * h;             // 反射を見る向きとの近さ
            s = s > 0 ? s * s : 0; s *= s; s *= s; s *= s;   // 16 乗
            int c[3];
            auto add = [&](float k, int red, int green, int blue) {
                c[0] = screen(c[0], (int)(red * k)); c[1] = screen(c[1], (int)(green * k)); c[2] = screen(c[2], (int)(blue * k));
            };
            if (mat == SKIN || mat == IVORY) {   // 今までの明るさに、色の付いた光を足す。光が当たらない側は、ふち光が目立つように少し暗くする
                const float u = 34 + clamp(d * 0.62f + 0.38f, 0, 1) * 168 + s * 50 + clamp(-d, 0, 1) * 22 - 46 * smooth((0.72f - d) / 0.9f);
                const Rgb base = ramp_at(kRamps[mat], (int)clamp(u, 0, 255));
                c[0] = base.r; c[1] = base.g; c[2] = base.b;
                add(smooth((r - 0.5f) / 0.46f) * smooth((side + 0.15f) / 0.8f) * 0.95f, 70, 170, 255);   // 青いふち光
                add(smooth((r - 0.62f) / 0.38f) * smooth((y - 0.2f) / 0.8f) * 0.35f, 255, 70, 170);      // 下から、背景の桃色
                add(smooth((d - 0.45f) / 0.6f) * 0.16f, 255, 170, 70);                                   // 暖かい光
                add(s * s * s * s * 0.75f, 255, 250, 235);                                               // つや
            } else {                           // 金属: 上は空、真ん中に暗い地平線、下は照り返し
                const float e = y * 0.92f + x * 0.18f;
                const float sky = 0.55f + 0.45f * smooth((-0.12f - e) / 0.55f) - 0.5f * smooth((-0.72f - e) / 0.25f);
                const float v = clamp((e < -0.12f ? sky : 0.12f + 0.62f * smooth((e + 0.02f) / 0.6f)) + 0.25f * smooth((r - 0.8f) / 0.2f), 0, 1);
                const bool copper = mat == BRONZE;
                c[0] = (int)(v * (copper ? 250 : 222));
                c[1] = (int)(v * (copper ? 172 : 230));
                c[2] = (int)(v * (copper ? 84 : 250));
                add(smooth((r - 0.55f) / 0.45f) * smooth(side / 0.8f) * 0.7f, 70, 170, 255);
                add(s * s * 0.95f, 255, 250, 230);
            }
            out[j][i] = {(uint8_t)clampi(c[0], 255), (uint8_t)clampi(c[1], 255), (uint8_t)clampi(c[2], 255)};
        }
}

void raster_shadow(float shadow) {
    static float now = -1;
    if (shadow == now) return;
    now = shadow;
    // 光の強さを k^2.4 倍にする。sRGB のままで計算できる。[0] は、光の強さが (1 - shadow)² 倍
    const float k[2] = {powf(1 - shadow, 2 / 2.4f), powf(1 - 0.25f * shadow, 1 / 2.4f)};
    for (int glow = 0; glow < 2; glow++)
        for (int i = 0; i < 256; i++) s_dim[glow][i] = (uint8_t)clamp(i * k[glow] - 14.025f * (1 - k[glow]) + 0.5f, 0, 255);
    for (int i = 0; i < RAMPS; i++) ramp(s_ramp[i], kRamps[i]);
    for (int i = 0; i < 256; i++) {            // 暗くなるほど、瞳の下側が光る
        const Rgb c = ramp_at(kRamps[EYE], i);
        const float g = smooth((i - 60) / 170.0f) * (1 - k[0]);
        s_ramp[EYE][i] = rgb(screen(s_dim[0][c.r], (int)(40 * g)), screen(s_dim[0][c.g], (int)(225 * g)), screen(s_dim[0][c.b], (int)(255 * g)));
    }
    for (int m = 0; m < kCaps; m++)
        for (int j = 0; j < kCapSize; j++)
            for (int i = 0; i < kCapSize; i++) {
                const Rgb c = s_cap_rgb[m][j][i];
                s_cap[kCapMat[m]][j][i] = dim(c.r, c.g, c.b, 0);
            }
    for (int c = 0; c < 9; c++)
        for (int i = 0; i < 32; i++) s_cloth[c][i] = dim(kCloth[c][i][0], kCloth[c][i][1], kCloth[c][i][2], c >= 1 && c <= 7);
    for (int y = 0; y < 32; y++)
        for (int i = 0; i < 32; i++) s_face[y][i] = dim(kHoodFace[y][i][0], kHoodFace[y][i][1], kHoodFace[y][i][2], 0);
    for (int i = 0; i < kBodyColorCount; i++) {
        const uint8_t *c = kBodyColors[i];
        s_body_color[i + 1] = dim(c[0], c[1], c[2], c[3]);
    }
}

void raster_flat(int mat, int r, int g, int b) { s_flat[mat] = mat == B_GLOW ? rgb(r, g, b) : dim(r, g, b, mat == B_SHINE); }

void raster_init() {
    if (!s_v) {
        s_v = (Vert *)malloc(kMaxVerts * sizeof(Vert));
        s_t = (Tri *)malloc(kMaxTris * (sizeof(Tri) + sizeof(Rows)));
        s_cap_rgb = (CapRgb *)malloc(kCaps * (sizeof(CapRgb) + kCapSize * sizeof(CapRow)));   // 元の絵の後ろに、今の暗さの絵を続けて置く
        if (!s_v || !s_t || !s_cap_rgb) abort();
        s_rows = (Rows *)(s_t + kMaxTris);
        for (int m = 0; m < kCaps; m++) {
            s_cap[kCapMat[m]] = (CapRow *)(s_cap_rgb + kCaps) + m * kCapSize;
            cap_make(s_cap_rgb[m], kCapMat[m]);
        }
    }
    raster_shadow(0);
    static const Ramp bg = {0, {{0, 38, 46, 92}, {130, 78, 84, 150}, {200, 142, 118, 176}, {255, 192, 146, 178}}};
    ramp(s_bg, bg);                            // 背景は暗くしないので、はじめにだけ作る
}

// ---------- 頂点の変換 ----------
static Vec to_head(float x, float y, float z) {   // 画面に固定した向きを、頭の座標系に直す（回転の転置）
    float k = 1.0f / sqrtf(x * x + y * y + z * z);
    return {(s_r[0] * x + s_r[3] * y + s_r[6] * z) * k, (s_r[1] * x + s_r[4] * y + s_r[7] * z) * k,
            (s_r[2] * x + s_r[5] * y + s_r[8] * z) * k};
}

void raster_begin(const float rot[9], float scale, float y, bool body) {
    memcpy(s_r, rot, sizeof s_r);
    s_scale = scale;
    s_y = y;
    s_body = body;
    float n = 1.0f / sqrtf(0.45f * 0.45f + 0.72f * 0.72f + 0.62f * 0.62f);
    s_light = to_head(-0.45f, -0.72f, 0.62f);
    s_half = to_head(-0.45f * n, -0.72f * n, 0.62f * n + 1);
    s_nv = s_nt = s_nb = 0;
    s_full = false;
}

int raster_put(Vec p, float u) {
    if (s_nv >= kMaxVerts) { s_full = true; return 0; }
    float x = (s_r[0] * p.x + s_r[1] * p.y + s_r[2] * p.z) * s_scale;
    float y = (s_r[3] * p.x + s_r[4] * p.y + s_r[5] * p.z) * s_scale + s_y;
    float z = (s_r[6] * p.x + s_r[7] * p.y + s_r[8] * p.z) * s_scale;
    float k = kEye / (kEye - z);
    s_v[s_nv] = {(int16_t)((kCx + x * k) * 32), (int16_t)((kCy + y * k) * 32), (int16_t)(z * 32), (int16_t)(clamp(u, 0, 255) * 64)};
    return s_nv++;
}

int raster_copy(int v, float u) {
    if (s_nv >= kMaxVerts) { s_full = true; return 0; }
    s_v[s_nv] = s_v[v];
    s_v[s_nv].u = (int16_t)(u * 64);
    return s_nv++;
}

void raster_tri(int a, int b, int c, int mat, bool both) {
    const Vert &p = s_v[a], &q = s_v[b], &r = s_v[c];
    int area = (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x);
    if (both ? area == 0 : area <= 0) return;   // 裏向き
    int lo = p.y < q.y ? p.y : q.y, hi = p.y < q.y ? q.y : p.y;
    if (r.y < lo) lo = r.y;
    if (r.y > hi) hi = r.y;
    int top = (lo + 15) >> 5, bottom = ((hi + 15) >> 5) - 1;   // 画素の中心がかかる行
    if (top < 0) top = 0;
    if (bottom > kFaceH - 1) bottom = kFaceH - 1;
    if (top > bottom) return;
    if (s_nt + s_nb >= kMaxTris) { s_full = true; return; }
    int i = mat < kBlend ? s_nt++ : kMaxTris - ++s_nb;
    s_t[i] = {(uint16_t)a, (uint16_t)b, (uint16_t)c, (uint16_t)mat};
    s_rows[i] = {(uint8_t)top, (uint8_t)bottom};
}

// 明るさ: 回り込む光 + 下からの照り返し + 広めのハイライト + 輪郭の光
static float shade(Vec n) {
    float d = n.x * s_light.x + n.y * s_light.y + n.z * s_light.z;
    float s = n.x * s_half.x + n.y * s_half.y + n.z * s_half.z;
    s = s > 0 ? s * s : 0; s *= s; s *= s; s *= s;   // 16 乗
    return 34 + clamp(d * 0.62f + 0.38f, 0, 1) * 168 + s * 50 + clamp(-d, 0, 1) * 22;
}

// 広げた八面体を折り直して、長さ 1 の法線に戻す
static Vec normal(const RigidVert &v) {
    int x = v.nu, y = v.nv, z = kOct - abs(x) - abs(y);
    if (z < 0) {
        x += x < 0 ? -z : z;
        y += y < 0 ? -z : z;
    }
    // 1 / sqrtf は遅い（平方根は関数の呼び出し、割り算は ROM の関数）ので、近い値から 2 回近づける。誤差は 10 万分の 1 より小さい
    const float n = (float)(x * x + y * y + z * z);
    uint32_t bits;
    float k;
    memcpy(&bits, &n, sizeof bits);
    bits = 0x5F3759DF - (bits >> 1);
    memcpy(&k, &bits, sizeof k);
    for (int i = 0; i < 2; i++) k *= 1.5f - 0.5f * n * k * k;
    return {x * k, y * k, z * k};
}

int raster_verts(const Part &part) {
    int base = s_nv;
    for (const RigidVert *v = part.verts, *end = v + part.nv; v < end; v++) {
        static constexpr float kP = 1.0f / 64;
        if (part.tex) {
            if (s_nv < kMaxTexVerts) s_tex[s_nv] = part.tex + (v - part.verts);
            else s_full = true;
        }
        if (part.mat < RAMPS && s_cap[part.mat]) {   // 明るさの代わりに、画面から見た法線の x と y を 8 bit ずつ入れる
            const Vec n = normal(*v);
            const int id = raster_put({v->x * kP, v->y * kP, v->z * kP}, 0);
            const int x = clampi((int)((s_r[0] * n.x + s_r[1] * n.y + s_r[2] * n.z) * 127.5f + 128), 255);
            const int y = clampi((int)((s_r[3] * n.x + s_r[4] * n.y + s_r[5] * n.z) * 127.5f + 128), 255);
            s_v[id].u = (int16_t)(y << 8 | x);
            continue;
        }
        raster_put({v->x * kP, v->y * kP, v->z * kP}, part.flat ? part.flat : shade(normal(*v)));
    }
    return base;
}

void raster_tris(const Part &part, int base) {
    for (const Block *b = part.blocks, *end = b + part.nb; b < end; b++) {
        auto tri = [&](int p, int q, int r) { raster_tri(b->flip ? r : p, q, b->flip ? p : r, part.mat); };
        const int at = base + b->first, n = b->cols;
        if (b->rows < 2)
            for (int j = 0; j < n - 1 + b->rows; j++) tri(at, at + 1 + j, at + 1 + (j + 1 < n ? j + 1 : 0));
        for (int half = 0; half < 2; half++)   // 四角形を半分に分けた三角形を、片方ずつ全部
            for (int row = at; row < at + (b->rows - 1) * n; row += n)
                for (int j = 0; j < n; j++) {
                    int p = row + j, q = row + (j + 1 < n ? j + 1 : 0);
                    tri(p, half ? q + n : q, half ? p + n : q + n);
                }
    }
}

// ---------- 塗り ----------
// 4×4 のベイヤー配列。RGB565 の色の段差を目立たなくする
static const uint8_t kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

// 切り上げ。ceilf は関数呼び出しになって遅い。画面の近くの値（−1024〜1024）だけで使う
static inline int iceil(float v) { return 2048 - (int)(2048.0f - v); }

static inline uint16_t blend(uint16_t dst, uint16_t src, uint32_t a) {   // a は 0〜32
    uint32_t d = (dst | (uint32_t)dst << 16) & 0x07E0F81F, s = (src | (uint32_t)src << 16) & 0x07E0F81F;
    d = (d + (((s - d) * a) >> 5)) & 0x07E0F81F;
    return (uint16_t)(d | d >> 16);
}

static void fill(const Tri &t, Rows rows, int y0, int y1, uint16_t *px) {
    const CapRow *const cap = t.mat < RAMPS ? s_cap[t.mat] : nullptr;
    const bool solid = t.mat < RAMPS && !cap, textured = t.mat >= RAMPS && t.mat < kBlend;   // textured は、絵か 2 次元の表を使うもの
    const int values = textured ? 4 : cap ? 3 : 2;
    Point pt[3];
    const uint16_t idx[3] = {t.a, t.b, t.c};
    for (int i = 0; i < 3; i++) {
        const Vert &v = s_v[idx[i]];
        pt[i] = {v.x * (1.0f / 32), v.y * (1.0f / 32), {v.z * (1.0f / 32), v.u * (1.0f / 64), 0, 0}};
        if (cap) {                             // 球の絵での位置（8 で 1 画素）に直す
            pt[i].v[1] = (v.u & 255) * 0.125f - 0.5f;
            pt[i].v[2] = (v.u >> 8 & 255) * 0.125f - 0.5f;
        }
        if (textured) {
            pt[i].v[2] = s_tex[idx[i]]->s * (1.0f / 64);
            pt[i].v[3] = s_tex[idx[i]]->t * (1.0f / 64);
        }
    }
    const Point *a = &pt[0], *b = &pt[1], *c = &pt[2], *w;
    if (a->y > b->y) { w = a; a = b; b = w; }
    if (b->y > c->y) { w = b; b = c; c = w; }
    if (a->y > b->y) { w = a; a = b; b = w; }
    // どの行でも、辺は上の頂点から同じ式で求める（隣の三角形とすき間ができない）
    float bx = b->x - a->x, by = b->y - a->y, cx = c->x - a->x, cy = c->y - a->y, area = bx * cy - cx * by;
    if (fabsf(area) < 1e-3f) return;
    float inv = 1.0f / area, gx[4], gy[4];
    static const float kFix[4] = {16384, 65536, 65536, 65536};
    int32_t step[4] = {}, at[4] = {};
    for (int k = 0; k < values; k++) {
        float p = b->v[k] - a->v[k], q = c->v[k] - a->v[k];
        gx[k] = (p * cy - q * by) * inv;
        gy[k] = (q * bx - p * cx) * inv;
        step[k] = (int32_t)(gx[k] * kFix[k]);
    }
    const int32_t dz = step[0], du = step[1], ds = step[2], dv = step[3];
    float sl = cx / cy, sab = by > 0 ? bx / by : 0, sbc = c->y > b->y ? (c->x - b->x) / (c->y - b->y) : 0;
    const bool long_left = area > 0;
    const int top = rows.top > y0 ? rows.top : y0, bottom = rows.bottom < y1 - 1 ? rows.bottom : y1 - 1;
    const uint16_t *table = solid ? s_ramp[t.mat] : nullptr;
    const uint8_t *tex = t.mat == SHELL ? kTexShell : kTexRim;
    const int last_row = (t.mat == SHELL ? kShellH : kRimH) - 1;
    const uint16_t flat = s_flat[t.mat];
    for (int y = top; y <= bottom; y++) {
        float fy = y + 0.5f, e1 = a->x + (fy - a->y) * sl;
        float e2 = fy < b->y ? a->x + (fy - a->y) * sab : b->x + (fy - b->y) * sbc;
        int xl = iceil((long_left ? e1 : e2) - 0.5f), xr = iceil((long_left ? e2 : e1) - 0.5f);
        if (xl < 0) xl = 0;
        if (xr > kFaceW) xr = kFaceW;
        if (xl >= xr) continue;
        float fx = xl + 0.5f - a->x, dy = fy - a->y;
        for (int k = 0; k < values; k++) at[k] = (int32_t)((a->v[k] + fx * gx[k] + dy * gy[k]) * kFix[k]);
        int32_t z = at[0], u = at[1], s = at[2], v = at[3];
        int16_t *zp = s_z + (y - y0) * kFaceW;
        uint16_t *row = px + (y - y0) * kFaceW;
        const uint8_t *bay = kBayer[y & 3];
        if (solid) {
            for (int x = xl; x < xr; x++, z += dz, u += du) {
                int16_t zz = (int16_t)(z >> 9);   // 1/32 画素
                if (zz < zp[x]) continue;
                zp[x] = zz;
                row[x] = table[clampi((u >> 16) + (bay[x & 3] >> 1) - 4, 255)];
            }
        } else if (cap) {
            for (int x = xl; x < xr; x++, z += dz, u += du, s += ds) {
                int16_t zz = (int16_t)(z >> 9);
                if (zz < zp[x]) continue;
                zp[x] = zz;
                int d = bay[x & 3] << 12;      // 球の絵の画素の境目を、網目でぼかす
                row[x] = cap[clampi((s + 0xF000 - d) >> 16, kCapSize - 1)][clampi((u + d) >> 16, kCapSize - 1)];
            }
        } else if (t.mat == B_GLOW) {   // 広い光は、濃さの段が見えないように網目でぼかす
            for (int x = xl; x < xr; x++, z += dz, u += du)
                if ((int16_t)(z >> 9) >= zp[x]) row[x] = blend(row[x], flat, clampi((u + (bay[x & 3] << 15)) >> 19, 32));
        } else if (!textured) {   // 縁のぼかしとほお。z は比べるだけで書かない
            for (int x = xl; x < xr; x++, z += dz, u += du)
                if ((int16_t)(z >> 9) >= zp[x]) row[x] = blend(row[x], flat, clampi(u >> 19, 32));
        } else if (t.mat == HOOD_FACE) {
            for (int x = xl; x < xr; x++, z += dz, u += du, s += ds) {
                int16_t zz = (int16_t)(z >> 9);
                if (zz < zp[x]) continue;
                zp[x] = zz;
                int d = bay[x & 3];   // 高さの段の境目も、網目でぼかす
                row[x] = s_face[clampi((s + (d << 12)) >> 16, 31)][clampi((u >> 16) + (d >> 1) - 4, 255) >> 3];
            }
        } else {
            for (int x = xl; x < xr; x++, z += dz, u += du, s += ds, v += dv) {
                int16_t zz = (int16_t)(z >> 9);
                if (zz < zp[x]) continue;
                zp[x] = zz;
                int texel = tex[clampi(v >> 16, last_row) * kTexW + clampi(s >> 16, kTexW - 1)];
                int light = (u >> 16) + (bay[x & 3] >> 1) - 4 + ((texel & 15) - 8) * 6;   // 6 は export_face.py の DELTA
                row[x] = s_cloth[texel >> 4][clampi(light, 255) >> 3];
            }
        }
    }
}

void face3d_band(int y0, int rows, uint16_t *px) {
    const int y1 = y0 + rows;
    for (int y = y0; y < y1; y++) {
        uint16_t *row = px + (y - y0) * kFaceW;
        for (int x = 0; x < 4; x++) row[x] = s_bg[clampi(y + (kBayer[y & 3][x] >> 1), 255)];
        for (int n = 4; n < kFaceW; n *= 2)   // 4 画素の繰り返しなので、あとは写すだけ
            memcpy(row + n, row, (n * 2 < kFaceW ? n : kFaceW - n) * 2);
        if (!s_body || y < kBodyTop || y >= kBodyTop + kBodyRows) continue;
        const Span span = kBodySpans[y - kBodyTop];   // 頭はいつも肩と胸より手前
        const uint8_t *src = kBodyPixels + span.at;
        for (int x = 0; x < span.n; x++) row[span.x + x] = s_body_color[src[x]];
    }
    memset(s_z, 0x80, rows * kFaceW * sizeof s_z[0]);   // 一番奥（-32640）
    for (int i = 0; i < s_nt; i++)
        if (s_rows[i].bottom >= y0 && s_rows[i].top < y1) fill(s_t[i], s_rows[i], y0, y1, px);
    for (int i = kMaxTris - 1; i >= kMaxTris - s_nb; i--)
        if (s_rows[i].bottom >= y0 && s_rows[i].top < y1) fill(s_t[i], s_rows[i], y0, y1, px);
}

FaceStats face3d_stats() { return {s_nv, s_nt + s_nb, s_full}; }
