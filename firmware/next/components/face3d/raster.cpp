#include "raster.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static constexpr int kMaxVerts = 1700, kMaxTris = 1800, kMaxTexVerts = 560;
static constexpr float kEye = 620;            // カメラまでの距離（小さいほど遠近が強い）
static constexpr float kCx = 160, kCy = 134;  // 頭の中心の画面での位置

// 計算した頂点。8 バイトの固定小数点で持つ
struct Vert { int16_t x, y, z, u; };   // 画面座標と奥行き（大きいほど手前）は 1/32 画素、u は 64 倍
struct Point { float x, y, v[4]; };    // 塗るときに浮動小数点に戻したもの。v は z, u, s, t
struct Tri { uint16_t a, b, c; uint8_t mat, top, bottom; };   // top〜bottom は行（両端を含む）

// 大きい 2 つは malloc で取る（実機では PSRAM に置かれる）。三角形は、不透明のものを前から、半透明のものを後ろから入れる
static Vert *s_v;
static Tri *s_t;
static const RigidVert *s_tex[kMaxTexVerts];   // 絵の位置 (s, t) を持つ、元の頂点
static int s_nv, s_nt, s_nb;
static bool s_full, s_body;
static int16_t s_z[kFaceBandRows * kFaceW];

static float s_r[9], s_scale, s_y;
static Vec s_light, s_half;                    // 頭の座標系での光と、反射を見る向き

// ---------- 色 ----------
static uint16_t s_ramp[RAMPS][256], s_cloth[9][32], s_face[32][32], s_body_color[256], s_flat[MATS], s_bg[256];
static float s_k[2] = {1, 1};                  // 今の強さ: [0] 暗くなる色、[1] 光って残る色

static uint16_t rgb(int r, int g, int b) { return (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3); }

// 光の強さを k^2.4 倍にした色。sRGB のままで計算できる
static uint16_t dim(int r, int g, int b, int glow) {
    float k = s_k[glow], c = 14.025f * (1 - k);
    auto f = [&](int v) { return (int)clamp(v * k - c + 0.5f, 0, 255); };
    return k == 1 ? rgb(r, g, b) : rgb(f(r), f(g), f(b));
}

static void ramp(uint16_t *out, const Ramp &p) {
    const Stop *s = p.stops;
    for (int i = 0; i < 256; i++) {
        while (i > s[1].at) s++;
        int n = s[1].at - s[0].at, k = i - s[0].at;
        out[i] = dim(s[0].r + (s[1].r - s[0].r) * k / n, s[0].g + (s[1].g - s[0].g) * k / n, s[0].b + (s[1].b - s[0].b) * k / n, p.glow);
    }
}

void raster_shadow(float shadow) {
    static float now = -1;
    if (shadow == now) return;
    now = shadow;
    s_k[0] = powf(1 - shadow, 2 / 2.4f);       // 光の強さが (1 - shadow)² 倍
    s_k[1] = powf(1 - 0.25f * shadow, 1 / 2.4f);
    for (int i = 0; i < RAMPS; i++) ramp(s_ramp[i], kRamps[i]);
    for (int c = 0; c < 9; c++)
        for (int i = 0; i < 32; i++) s_cloth[c][i] = dim(kCloth[c][i][0], kCloth[c][i][1], kCloth[c][i][2], c >= 1 && c <= 7);
    for (int y = 0; y < 32; y++)
        for (int i = 0; i < 32; i++) s_face[y][i] = dim(kHoodFace[y][i][0], kHoodFace[y][i][1], kHoodFace[y][i][2], 0);
    for (int i = 0; i < kBodyColorCount; i++) {
        const uint8_t *c = kBodyColors[i];
        s_body_color[i + 1] = dim(c[0], c[1], c[2], c[3]);
    }
}

void raster_flat(int mat, int r, int g, int b) { s_flat[mat] = dim(r, g, b, mat == B_SHINE); }

void raster_init() {
    if (!s_v) {
        s_v = (Vert *)malloc(kMaxVerts * sizeof(Vert));
        s_t = (Tri *)malloc(kMaxTris * sizeof(Tri));
        if (!s_v || !s_t) abort();
        static const Ramp bg = {0, {{0, 38, 46, 92}, {130, 78, 84, 150}, {200, 142, 118, 176}, {255, 192, 146, 178}}};
        ramp(s_bg, bg);                        // 背景は暗くしないので、はじめに 1 回だけ作る
    }
    raster_shadow(0);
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
    s_t[mat < kBlend ? s_nt++ : kMaxTris - ++s_nb] = {(uint16_t)a, (uint16_t)b, (uint16_t)c, (uint8_t)mat, (uint8_t)top, (uint8_t)bottom};
}

// 明るさ: 回り込む光 + 下からの照り返し + 広めのハイライト + 輪郭の光
static float shade(Vec n) {
    float d = n.x * s_light.x + n.y * s_light.y + n.z * s_light.z;
    float s = n.x * s_half.x + n.y * s_half.y + n.z * s_half.z;
    s = s > 0 ? s * s : 0; s *= s; s *= s; s *= s;   // 16 乗
    return 34 + clamp(d * 0.62f + 0.38f, 0, 1) * 168 + s * 50 + clamp(-d, 0, 1) * 22;
}

int raster_verts(const Part &part) {
    int base = s_nv;
    for (const RigidVert *v = part.verts, *end = v + part.nv; v < end; v++) {
        static constexpr float kP = 1.0f / 64, kN = 1.0f / 32767;
        if (s_nv < kMaxTexVerts) s_tex[s_nv] = v;
        else if (part.mat >= SHELL) s_full = true;
        raster_put({v->x * kP, v->y * kP, v->z * kP}, part.flat ? part.flat : shade({v->nx * kN, v->ny * kN, v->nz * kN}));
    }
    return base;
}

void raster_tris(const Part &part, int base) {
    for (int i = 0; i < part.nt; i++)
        raster_tri(base + part.tris[i][0], base + part.tris[i][1], base + part.tris[i][2], part.mat);
}

// ---------- 塗り ----------
// 4×4 のベイヤー配列。RGB565 の色の段差を目立たなくする
static const uint8_t kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

// 切り上げ。ceilf は関数呼び出しになって遅い。画面の近くの値（−1024〜1024）だけで使う
static inline int iceil(float v) { return 2048 - (int)(2048.0f - v); }
static inline int clampi(int v, int hi) { return v < 0 ? 0 : v > hi ? hi : v; }

static inline uint16_t blend(uint16_t dst, uint16_t src, uint32_t a) {   // a は 0〜32
    uint32_t d = (dst | (uint32_t)dst << 16) & 0x07E0F81F, s = (src | (uint32_t)src << 16) & 0x07E0F81F;
    d = (d + (((s - d) * a) >> 5)) & 0x07E0F81F;
    return (uint16_t)(d | d >> 16);
}

static void fill(const Tri &t, int y0, int y1, uint16_t *px) {
    const bool solid = t.mat < RAMPS, textured = !solid && t.mat < kBlend;   // textured は、絵か 2 次元の表を使うもの
    const int values = textured ? 4 : 2;
    Point pt[3];
    const uint16_t idx[3] = {t.a, t.b, t.c};
    for (int i = 0; i < 3; i++) {
        const Vert &v = s_v[idx[i]];
        pt[i] = {v.x * (1.0f / 32), v.y * (1.0f / 32), {v.z * (1.0f / 32), v.u * (1.0f / 64), 0, 0}};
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
    const int top = t.top > y0 ? t.top : y0, bottom = t.bottom < y1 - 1 ? t.bottom : y1 - 1;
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
        if (!s_body || y < kBody.y || y >= kBody.y + kBody.h) continue;
        const uint8_t *src = kBodyPixels + (y - kBody.y) * kBody.w;   // 頭はいつも肩と胸より手前
        for (int x = 0; x < kBody.w; x++)
            if (src[x]) row[kBody.x + x] = s_body_color[src[x]];
    }
    memset(s_z, 0x80, rows * kFaceW * sizeof s_z[0]);   // 一番奥（-32640）
    for (int i = 0; i < s_nt; i++)
        if (s_t[i].bottom >= y0 && s_t[i].top < y1) fill(s_t[i], y0, y1, px);
    for (int i = kMaxTris - 1; i >= kMaxTris - s_nb; i--)
        if (s_t[i].bottom >= y0 && s_t[i].top < y1) fill(s_t[i], y0, y1, px);
}

FaceStats face3d_stats() { return {s_nv, s_nt + s_nb, s_full}; }
