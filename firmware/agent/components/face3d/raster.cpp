#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include "raster.h"
#include "rain.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <type_traits>

static constexpr int kMaxVerts = 2700, kMaxTris = 2900;   // 両手の分（約 650 頂点、見える三角形 約 650）と、口の場所の空き（下の kSlot）を足した
static constexpr float kEye = 620 * kFaceScale;     // カメラまでの距離（小さいほど遠近が強い）
static constexpr float kCx = kFaceCx, kCy = kFaceCy;  // 頭の中心の画面での位置

// 計算した頂点。8 バイトの固定小数点で持つ
struct Vert { int16_t x, y, z, u; };   // 画面座標と奥行き（大きいほど手前）は 1/32 画素、u は 64 倍
struct Tri { uint16_t a, b, c; uint8_t mat, kind; };
enum Kind : uint8_t { K_SOLID, K_CAP, K_GLOW, K_BLEND, K_FACE, K_CLOTH, K_FLAT };
using Row = std::conditional_t<(kFaceH > 256), uint16_t, uint8_t>;   // 行の番号。256 行までの画面は 1 バイトで持つ
// 上端と下端を 1 回で読み込む。下端を上位に置くと、帯の先頭との比較にシフトが要らない。
struct Rows {
    using Word = std::conditional_t<(kFaceH > 256), uint32_t, uint16_t>;
    static constexpr int shift = sizeof(Row) * 8;
    Word bits;
    Row top() const { return (Row)bits; }
    Row bottom() const { return bits >> shift; }
    static Rows make(int top, int bottom) { return {(Word)(top | ((unsigned)bottom << shift))}; }
};

// 大きい 2 つは malloc で取る（実機では PSRAM に置かれる）。三角形は、不透明のものを前から、半透明のものを後ろから入れる
static Vert *s_v;
static Tri *s_t;
static Rows *s_rows;                           // 帯ごとに全部調べるので、三角形と分けて詰める。三角形の領域の後ろに置く
// 柄を持つ部品は各素材につき 1 つ。手の頂点数が変わるので先頭番号だけ毎回更新する。
struct Mapping { const TexPos *tex; int base; };
static Mapping s_map[kBlend - SHELL];
// 複数の帯にまたがる三角形の補間係数。フレーム内だけ再利用し、衝突したら計算し直す。
struct Gradients {
    int32_t step[4], down[4];
    uint32_t at[4];
};
struct Entry { const Tri *tri; Gradients gradients; };
static constexpr int kSlotBits = 7, kSlots = 1 << kSlotBits;
static Entry *s_cache;
static int s_nv, s_nt, s_nb;
// 続けて入れた三角形は場所も近いので、16 個ずつの組がかかる行を持ち、帯にかからない組は 1 回比べるだけで飛ばす（三角形の番号の順は変えない）
static constexpr int kGroup = 16;
static_assert(kFaceW % 4 == 0, "背景は 1 行を 4 画素ずつ書く");
static Rows s_group[(kMaxTris + kGroup - 1) / kGroup];   // 三角形が 1 つもない組は top > bottom
static bool s_full, s_body;
// 描いた三角形がかかる行の範囲（このフレームと前のフレーム。top > bottom なら空）と、次は画面全体を描き直す印
static int s_top = kFaceH, s_bottom = -1, s_prev_top = kFaceH, s_prev_bottom = -1;
static bool s_all = true;
static int s_left, s_right;
alignas(4) static int16_t s_z[kFaceBandRows * kFaceW];

static float s_r[9], s_scale, s_y;
static Vec s_light, s_half;                    // 頭の座標系での光と、反射を見る向き

// ---------- 色 ----------
static constexpr int kPad = 8;   // 布の明暗の差を足したときの余白
static uint16_t *s_ramp[RAMPS];
static Kind s_kind[MATS];
// 1 texel = 16 × 色番号 + しわ。色の間隔を 60 段にすると、8 倍した添字が
// 6 × (texel + 4 × (texel & 0xf0)) ＋ 定数になる。6 は export_face.py の DELTA。
static constexpr int kClothStride = 60, kDelta = 6;
static_assert(kClothStride * 8 == (16 + 4 * 16) * kDelta);
static constexpr int kClothBias = kPad * 8 - 8 * kDelta - 4;   // しわの中心と網目の中心を引く
static uint16_t s_cloth[9 * kClothStride], s_face[32][1 + 32 + 1], s_body_color[256], s_flat[MATS], s_bg[256];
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
static constexpr int kCapStride = 64;          // 今の暗さの絵の 1 行。上下左右に 1 画素ずつ端の色を足す（塗るときの番号は -1〜32 になる）
typedef Rgb CapRgb[kCapSize][kCapSize];
static CapRgb *s_cap_rgb;                      // 明るい元の絵
static uint16_t *s_cap[RAMPS];                 // 今の暗さの絵の [0][0]。[法線の y * kCapStride + 法線の x]。球の絵を使わない素材は nullptr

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
            if (mat == SKIN || mat == IVORY) {   // 主な光の明るさに、色の付いた光を足す。光が当たらない側は、ふち光が目立つように少し暗くする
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
    s_all = true;   // 肩と胸の色も変わる
    // 光の強さを k^2.4 倍にする。sRGB のままで計算できる。[0] は、光の強さが (1 - shadow)² 倍
    const float k[2] = {powf(1 - shadow, 2 / 2.4f), powf(1 - 0.25f * shadow, 1 / 2.4f)};
    for (int glow = 0; glow < 2; glow++)
        for (int i = 0; i < 256; i++) s_dim[glow][i] = (uint8_t)clamp(i * k[glow] - 14.025f * (1 - k[glow]) + 0.5f, 0, 255);
    for (int i = 0; i < RAMPS; i++) {
        if (s_kind[i] == K_FLAT) {
            const Stop &c = kRamps[i].stops[0];
            s_flat[i] = dim(c.r, c.g, c.b, kRamps[i].glow);
        } else if (s_kind[i] == K_SOLID && i != EYE) {
            ramp(s_ramp[i], kRamps[i]);
        }
    }
    for (int i = 0; i < 256; i++) {            // 暗くなるほど、瞳の下側が光る
        const Rgb c = ramp_at(kRamps[EYE], i);
        const float g = smooth((i - 60) / 170.0f) * (1 - k[0]);
        s_ramp[EYE][i] = rgb(screen(s_dim[0][c.r], (int)(40 * g)), screen(s_dim[0][c.g], (int)(225 * g)), screen(s_dim[0][c.b], (int)(255 * g)));
    }
    for (int m = 0; m < kCaps; m++) {
        uint16_t *ball = s_cap[kCapMat[m]];
        for (int j = 0; j < kCapSize; j++) {
            uint16_t *row = ball + j * kCapStride;
            for (int i = 0; i < kCapSize; i++) {
                const Rgb c = s_cap_rgb[m][j][i];
                row[i] = dim(c.r, c.g, c.b, 0);
            }
            row[-1] = row[0];
            row[kCapSize] = row[kCapSize - 1];
        }
        const int bytes = (kCapSize + 2) * sizeof(uint16_t);
        memcpy(ball - kCapStride - 1, ball - 1, bytes);
        memcpy(ball + kCapSize * kCapStride - 1, ball + (kCapSize - 1) * kCapStride - 1, bytes);
    }
    for (int c = 0; c < 9; c++)
        for (int i = -kPad; i < 32 + kPad; i++) {   // 両端に端の色を足す（明るさの番号は -7〜37 になる）
            const uint8_t *k = kCloth[c][clampi(i, 31)];
            s_cloth[c * kClothStride + kPad + i] = dim(k[0], k[1], k[2], c >= 1 && c <= 7);
        }
    for (int y = 0; y < 32; y++)
        for (int i = -1; i <= 32; i++) {            // 両端に端の色を足す（明るさの番号は -1〜32 になる）
            const uint8_t *k = kHoodFace[y][clampi(i, 31)];
            s_face[y][1 + i] = dim(k[0], k[1], k[2], 0);
        }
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
        s_cap_rgb = (CapRgb *)malloc(kCaps * (sizeof(CapRgb) + (kCapSize + 2) * kCapStride * 2));   // 元の絵の後ろに、今の暗さの絵を続けて置く
        s_cache = (Entry *)malloc(kSlots * sizeof(Entry));   // 空きがなければ帯ごとに再計算
        if (!s_v || !s_t || !s_cap_rgb) abort();
        s_rows = (Rows *)(s_t + kMaxTris);
        for (int m = 0; m < kCaps; m++) {
            s_cap[kCapMat[m]] = (uint16_t *)(s_cap_rgb + kCaps) + (m * (kCapSize + 2) + 1) * kCapStride + 1;
            cap_make(s_cap_rgb[m], kCapMat[m]);
        }
    }
    // 球の絵と色表は併用しない。まつ毛など全段が同じ色の素材は奥行きだけ補間する。
    static uint16_t tables[RAMPS - kCaps][256];
    int n = 0;
    for (int mat = 0; mat < RAMPS; mat++) {
        if (s_cap[mat]) {
            s_kind[mat] = K_CAP;
            continue;
        }
        const Ramp &p = kRamps[mat];
        const Stop &first = p.stops[0];
        bool flat = mat != EYE;   // 瞳は暗転時に独自のグラデーションを作る
        for (const Stop &c : p.stops) {
            if (c.r != first.r || c.g != first.g || c.b != first.b) flat = false;
            if (c.at == 255) break;
        }
        s_kind[mat] = flat ? K_FLAT : K_SOLID;
        if (!flat) s_ramp[mat] = tables[n++];
    }
    for (int mat = RAMPS; mat < MATS; mat++)
        s_kind[mat] = mat == HOOD_FACE ? K_FACE : mat < kBlend ? K_CLOTH : mat == B_GLOW ? K_GLOW : K_BLEND;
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
    s_scale = scale * kFaceScale;
    s_y = y * kFaceScale;
    if (s_body != (body && kFaceScale == 1.0f)) s_all = true;
    s_body = body && kFaceScale == 1.0f;   // 肩と胸は画素の絵なので、倍率を変えたときは出さない
    s_prev_top = s_top, s_prev_bottom = s_bottom, s_top = kFaceH, s_bottom = -1;
    float n = 1.0f / sqrtf(0.45f * 0.45f + 0.72f * 0.72f + 0.62f * 0.62f);
    s_light = to_head(-0.45f, -0.72f, 0.62f);
    s_half = to_head(-0.45f * n, -0.72f * n, 0.62f * n + 1);
    s_nv = s_nt = s_nb = 0;
    s_left = kFaceW * 32;
    s_right = 0;
    if (s_cache) {
        for (int i = 0; i < kSlots; i++) s_cache[i].tri = nullptr;
    }
    for (Rows &g : s_group) g = Rows::make((Row)~0u, 0);
    s_full = false;
}

// 射影した頂点の横幅を記録する。raster_copy は同じ位置なので更新不要。
static inline int16_t screen_x(float x) {
    const int16_t sx = (int16_t)((kCx + x) * 32);
    if (sx < s_left) s_left = sx;
    if (sx > s_right) s_right = sx;
    return sx;
}

int raster_put(Vec p, float u) {
    if (s_nv >= kMaxVerts) { s_full = true; return 0; }
    float x = (s_r[0] * p.x + s_r[1] * p.y + s_r[2] * p.z) * s_scale;
    float y = (s_r[3] * p.x + s_r[4] * p.y + s_r[5] * p.z) * s_scale + s_y;
    float z = (s_r[6] * p.x + s_r[7] * p.y + s_r[8] * p.z) * s_scale;
    // kEye / (kEye - z)。割り算は ROM の関数で遅いので、1 + t + t² から 2 回近づける（t = z / kEye は ±0.3 まで。誤差は 100 万分の 1 より小さい）
    const float t = z * (1 / kEye), d = 1 - t, k0 = 1 + t + t * t, k1 = k0 * (2 - d * k0), k = k1 * (2 - d * k1);
    s_v[s_nv] = {screen_x(x * k), (int16_t)((kCy + y * k) * 32), (int16_t)(z * 32), (int16_t)(clamp(u, 0, 255) * 64)};
    return s_nv++;
}

int raster_put_view(Vec p, Vec n) {
    if (s_nv >= kMaxVerts) { s_full = true; return 0; }
    const float x = p.x * s_scale, y = p.y * s_scale + s_y, z = p.z * s_scale;
    // raster_put と同じ近づけ方。手はカメラの近くまで来る（突きで t が 0.6 ほど）: 誤差は t の 12 乗で、それでも 0.3% より小さい
    const float t = z * (1 / kEye), d = 1 - t, k0 = 1 + t + t * t, k1 = k0 * (2 - d * k0), k = k1 * (2 - d * k1);
    const int nx = clampi((int)(n.x * 127.5f + 128), 255), ny = clampi((int)(n.y * 127.5f + 128), 255);
    s_v[s_nv] = {screen_x(x * k), (int16_t)((kCy + y * k) * 32), (int16_t)(z * 32), (int16_t)(ny << 8 | nx)};
    return s_nv++;
}

int raster_copy(int v, float u) {
    if (s_nv >= kMaxVerts) { s_full = true; return 0; }
    s_v[s_nv] = s_v[v];
    s_v[s_nv].u = (int16_t)(u * 64);
    return s_nv++;
}

// 口の場所。頂点と三角形を決まった数だけ空けておくので、あとから口だけを作り直しても、ほかの番号と塗る順は変わらない。
// 口・歯・舌の 3 枚で、1 枚は 78 頂点、塗り 24 と縁 48（歯は塗りも半透明）。空いた三角形は、どの帯にも掛からない行にしておく
static constexpr int kSlot[3] = {234, 48, 168};
static int s_slot[3], s_end[3];

void raster_slot(bool again) {
    if (again) {   // 前のフレームの続きに戻れるように、終わりの数を覚えておく
        s_end[0] = s_nv, s_end[1] = s_nt, s_end[2] = s_nb;
        s_nv = s_slot[0], s_nt = s_slot[1], s_nb = s_slot[2];
        if (s_cache) for (int i = 0; i < kSlots; i++) s_cache[i].tri = nullptr;   // 同じ場所の三角形が変わる
    } else {
        s_slot[0] = s_nv, s_slot[1] = s_nt, s_slot[2] = s_nb;
        if (s_nv + kSlot[0] > kMaxVerts || s_nt + s_nb + kSlot[1] + kSlot[2] > kMaxTris) s_full = true, s_nv = s_nt = s_nb = 0;   // 入りきらない（絵は欠ける）。空きを入れ物の外に書かないように、初めから入れ直す
    }
}

void raster_slot_end(bool again) {
    for (int i = s_nt; i < s_slot[1] + kSlot[1]; i++) s_rows[i] = Rows::make((Row)~0u, 0);
    for (int i = s_nb; i < s_slot[2] + kSlot[2]; i++) s_rows[kMaxTris - 1 - i] = Rows::make((Row)~0u, 0);
    for (int k = 0; k < 3; k++) (k == 0 ? s_nv : k == 1 ? s_nt : s_nb) = again ? s_end[k] : s_slot[k] + kSlot[k];
}

void raster_rows(int v, int *y0, int *y1) {
    int lo = kFaceH * 32, hi = 0;
    for (; v < s_nv; v++) lo = std::min<int>(lo, s_v[v].y), hi = std::max<int>(hi, s_v[v].y);
    *y0 = std::max(lo, 0) / 32, *y1 = std::min(hi / 32 + 1, kFaceH);
    if (*y1 < *y0) *y1 = *y0;
}

void raster_tri(int a, int b, int c, int mat, bool both) {
    const Vert &p = s_v[a], &q = s_v[b], &r = s_v[c];
    int area = (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x);
    if (both ? area == 0 : area <= 0) return;   // 裏向き
    // 帯をまたいでも頂点の並べ替えは 1 回。高さが同じときは元の順を保つ。
    int lo = p.y, mid = q.y, hi = r.y;
    if (lo > mid) { std::swap(lo, mid); std::swap(a, b); }
    if (mid > hi) { std::swap(mid, hi); std::swap(b, c); }
    if (lo > mid) { std::swap(lo, mid); std::swap(a, b); }
    int top = (lo + 15) >> 5, bottom = ((hi + 15) >> 5) - 1;   // 画素の中心がかかる行
    if (top < 0) top = 0;
    if (bottom > kFaceH - 1) bottom = kFaceH - 1;
    if (top > bottom) return;
    if (s_nt + s_nb >= kMaxTris) { s_full = true; return; }
    if (top < s_top) s_top = top;
    if (bottom > s_bottom) s_bottom = bottom;
    int i = mat < kBlend ? s_nt++ : kMaxTris - ++s_nb;
    s_t[i] = {(uint16_t)a, (uint16_t)b, (uint16_t)c, (uint8_t)mat, (uint8_t)s_kind[mat]};
    s_rows[i] = Rows::make(top, bottom);
    Rows &g = s_group[i / kGroup];
    if (top < g.top() || bottom > g.bottom())
        g = Rows::make(std::min<int>(top, g.top()), std::max<int>(bottom, g.bottom()));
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
    if (part.tex) s_map[part.mat - SHELL] = {part.tex, base};
    for (int i = 0; i < part.nv; i++) {
        const RigidVert *v = part.verts + (part.indices ? part.indices[i] : i);
        static constexpr float kP = 1.0f / 64;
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
        auto tri = [&](int p, int q, int r) { raster_tri(b->flip ? r : p, q, b->flip ? p : r, part.mat, part.mat == LINING); };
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
static constexpr uint8_t kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
// 網目の 1 行を 4 bit ずつ 2 回くり返して 32 bit に詰めたもの（half は値を半分にしたもの）。塗るときは、x 列目の値が
// bit p から入るように回しておき、1 画素ごとに rot4 で 4 bit 回す。表を引かず、& 1 つで取り出せる
static constexpr uint32_t bay_pack(int y, bool half) {
    uint32_t w = 0;
    for (int i = 0; i < 8; i++) w |= (uint32_t)(kBayer[y][i & 3] >> half) << 4 * i;
    return w;
}
static constexpr uint32_t kBayPack[2][4] = {{bay_pack(0, 0), bay_pack(1, 0), bay_pack(2, 0), bay_pack(3, 0)},
                                            {bay_pack(0, 1), bay_pack(1, 1), bay_pack(2, 1), bay_pack(3, 1)}};
static constexpr uint32_t rotr(uint32_t w, int n) { return n ? w >> n | w << (32 - n) : w; }
static inline uint32_t rot4(uint32_t w) { return w >> 4 | w << 28; }
// 各行の最初の画素に合わせた網目を用意しておく。
template<int K> static inline uint32_t bay_word(int y, int x) {
    constexpr int p = K == K_CAP ? 12 : K == K_GLOW ? 15 : 0;
    constexpr bool half = K == K_SOLID || K == K_CLOTH;
    struct Words {
        uint32_t w[4][4] = {};
        constexpr Words() {
            for (int j = 0; j < 4; ++j)
                for (int i = 0; i < 4; ++i) w[j][i] = rotr(kBayPack[half][j], (4 * i - p) & 31);
        }
    };
    static constexpr Words words;
    return words.w[y & 3][x & 3];
}

static inline uint16_t blend(uint32_t d, uint32_t s, uint32_t a) {   // a は 0〜32
    d = (d | d << 16) & 0x07E0F81F, s = (s | s << 16) & 0x07E0F81F, d = (d + (((s - d) * a) >> 5)) & 0x07E0F81F;
    return (uint16_t)(d | d >> 16);
}

// (n * inv) >> cut を 32 bit で返す。cut は 1〜63
static inline int32_t scale(int32_t n, int32_t inv, int cut) {
    const int64_t p = (int64_t)n * inv;
    return cut < 32 ? (int32_t)((uint32_t)p >> cut | (uint32_t)(p >> 32) << (32 - cut)) : (int32_t)(p >> 32) >> (cut - 32);
}

#if defined(__XTENSA__) && defined(CONFIG_IDF_TARGET_ESP32S3) && defined(__OPTIMIZE__) && !defined(CONFIG_ESP_SYSTEM_USE_FRAME_POINTER)
#define FACE3D_S3_CLOTH
// S3 の布だけ、補間値と増分を行の最後までレジスタに置く。count > 0。
// loop の開始後は count を作業用に再利用する。計算式は下の C++ 版と同じ。
template<int H> [[gnu::always_inline]] static inline void cloth_span(
    uint16_t *dst, int16_t *depth, int count, int32_t z, int32_t u, int32_t s, int32_t v,
    uint32_t bw, int dz, int du, int ds, int dv, const uint8_t *tex) {
    static_assert(kTexW == 256 && kDelta == 6 && (H == 128 || H == 16));
    // 両軸とも中央を 0 とし、clamps で -128〜127 に収める。
    // 縦は小数を drop bit 残したまま飽和させ、最後に切り捨てる。
    constexpr int drop = H == 128 ? 1 : 4;
    const uint8_t *center = tex + (H / 2) * kTexW + kTexW / 2;
    int r;
    asm volatile(
        "ssai 4\n"
        "loop %[t], 2f\n"
        "l16si %[t], %[depth], 0\n"
        "srai %[r], %[z], 9\n"
        "blt %[r], %[t], 1f\n"
        "s16i %[r], %[depth], 0\n"
        "srai %[r], %[v], %[shift]\n"
        "addi %[r], %[r], -128\n"
        "clamps %[r], %[r], 7\n"
        "srai %[r], %[r], %[drop]\n"
        "slli %[r], %[r], 8\n"
        "srai %[t], %[s], 16\n"
        "addi %[t], %[t], -128\n"
        "clamps %[t], %[t], 7\n"
        "add %[r], %[r], %[t]\n"
        "add %[r], %[r], %[tex]\n"
        "l8ui %[r], %[r], 0\n"
        // (texel + 4 * (texel & 0xf0)) * 6 + 網目 + 明るさ
        "movi.n %[t], -16\n"
        "and %[t], %[r], %[t]\n"
        "addx4 %[t], %[t], %[r]\n"
        "addx2 %[t], %[t], %[t]\n"
        "extui %[r], %[bw], 0, 4\n"
        "addx2 %[t], %[t], %[r]\n"
        "srai %[r], %[u], 16\n"
        "add %[t], %[t], %[r]\n"
        "srai %[t], %[t], 3\n"
        "movi %[r], %[palette]\n"
        "addx2 %[r], %[t], %[r]\n"
        "l16ui %[t], %[r], 0\n"
        "s16i %[t], %[dst], 0\n"
        "1:\n"
        "src %[bw], %[bw], %[bw]\n"
        "add %[z], %[z], %[dz]\n"
        "add %[u], %[u], %[du]\n"
        "add %[s], %[s], %[ds]\n"
        "add %[v], %[v], %[dv]\n"
        "addi.n %[depth], %[depth], 2\n"
        "addi.n %[dst], %[dst], 2\n"
        "2:\n"
        "nop.n\n"
        : [dst] "+&a"(dst), [depth] "+&a"(depth), [t] "+&a"(count), [r] "=&a"(r),
          [z] "+&a"(z), [u] "+&a"(u), [s] "+&a"(s), [v] "+&a"(v), [bw] "+&a"(bw)
        : [dz] "a"(dz), [du] "a"(du), [ds] "a"(ds), [dv] "a"(dv),
          [tex] "a"(center), [shift] "i"(16 - drop), [drop] "i"(drop), [palette] "i"(s_cloth)
        : "memory");
}
#endif

// 塗りの準備も行の計算も、整数だけで行う。位置は 1/32 画素。値は、画素 (x, y) で at + x * step + y * down（あふれた上の桁は捨ててよい）。
// 塗り方（K）ごとに別の関数にする。1 つにまとめると、値がレジスターに収まらず、準備の命令が増える
template <int K> [[gnu::noinline]] static void fill(const Tri &t, Rows rows, int y0, int y1, uint16_t *px) {
    constexpr bool cap = K == K_CAP;
    constexpr int values = K == K_CLOTH ? 4 : K == K_CAP || K == K_FACE ? 3 : K == K_FLAT ? 1 : 2;   // z, u, s, t（球の絵を使うものは z, 横, 縦）
    const int mat = t.mat;
    const int ia = t.a, ib = t.b, ic = t.c;
    const Vert a = s_v[ia], b = s_v[ib], c = s_v[ic];
    // どの行でも、辺は上の頂点から同じ式で求める（隣の三角形とすき間ができない）
    const int bx = b.x - a.x, by = b.y - a.y, cx = c.x - a.x, cy = c.y - a.y, area = bx * cy - cx * by;
    if (area > -2 && area < 2) return;
    const int top = rows.top() > y0 ? rows.top() : y0, bottom = rows.bottom() < y1 - 1 ? rows.bottom() : y1 - 1;
    Gradients local;
    Entry *entry = nullptr;
    if constexpr (values >= 3) {
        // 連続する三角形と格子の同じ列が重なりにくいよう、乗算した上位ビットを使う。
        if (s_cache && (rows.top() < y0 || rows.bottom() >= y1))
            entry = &s_cache[((uint32_t)(&t - s_t) * 2654435769u) >> (32 - kSlotBits)];
    }
    // 帯をまたぐ場合はキャッシュ上で直接係数を作り、1 行目の値だけ手元に持つ。
    Gradients &g = entry ? entry->gradients : local;
    if (!entry || entry->tri != &t) {
        auto &[step, down, at] = g;
        // 1 / 面積: 16 bit の割り算の答えを 1 回近づけて、2^62 / (面積 << sh) を 31 bit で持つ。64 bit の計算は、32 bit どうしの掛け算だけにする
        const int sh = __builtin_clz(abs(area));
        const uint32_t an = (uint32_t)abs(area) << sh, r0 = 0xFFFFFFFFu / (an >> 16);
        const uint32_t r1 = (uint32_t)((uint64_t)r0 * (uint32_t)(((1ull << 49) - (uint64_t)an * r0) >> 17) >> 17);
        const int32_t inv = (r1 >> 31 ? 0x7FFFFFFF : (int32_t)r1) * (area < 0 ? -1 : 1);
        auto value = [&](int k, int i, const Vert &v) -> int {   // 頂点での値
            if (k == 0) return v.z;
            if constexpr (cap) return (k == 1 ? v.u : v.u >> 8) & 255;
            if (k == 1) return v.u;
            const Mapping &map = s_map[mat - SHELL];
            const TexPos &uv = map.tex[i - map.base];
            return k == 2 ? uv.s : uv.t;
        };
        for (int k = 0; k < values; k++) {
            const int bits = k == 0 ? 14 : cap ? 18 : 15, cut = 62 - sh - bits, va = value(k, ia, a), p = value(k, ib, b) - va, q = value(k, ic, c) - va;
            step[k] = scale(p * cy - q * by, inv, cut), down[k] = scale(q * bx - p * cx, inv, cut);
            at[k] = va * (1u << (bits - 5)) - (k && cap ? 32768 : 0) + (int32_t)(((int64_t)(16 - a.x) * step[k] + (int64_t)(16 - a.y) * down[k]) >> 5);
        }
        if (entry) entry->tri = &t;
    }
    const int32_t *step = g.step;
    int32_t down[4];
    uint32_t at[4] = {};
    for (int k = 0; k < values; k++) {
        down[k] = g.down[k];
        at[k] = g.at[k] + top * (uint32_t)down[k];
    }
    if constexpr (cap) at[2] += 0xF000;
    if constexpr (K == K_CLOTH) at[1] += kClothBias << 16;
    [[maybe_unused]] const int32_t dz = step[0], du = values >= 2 ? step[1] : 0, ds = values >= 3 ? step[2] : 0, dv = values >= 4 ? step[3] : 0;
    // 辺の x（1/32 画素の 2^14 倍。切り上げの分を先に足しておく）。行の中心は 32 * y + 16。長い辺（a→c）と、b で折れる短い辺を、左と右に分けて持つ
    // この帯で使う短辺だけ傾きを求める。
    const int yb = (b.y + 15) >> 5, sl = cx * 16384 / cy;
    const int sab = top < yb && by > 0 ? bx * 16384 / by : 0;
    const int sbc = bottom >= yb && c.y > b.y ? (c.x - b.x) * 16384 / (c.y - b.y) : 0;
    const uint32_t up = (16 << 14) - 1, ebc = b.x * 16384 + (uint32_t)(yb * 32 + 16 - b.y) * sbc + up;
    [[maybe_unused]] const uint16_t *const table = s_ramp[K == K_SOLID ? mat : 0], flat = s_flat[mat];
    [[maybe_unused]] const uint16_t *const ball = s_cap[K == K_CAP ? mat : 0];
    [[maybe_unused]] const uint8_t *const tex = mat == SHELL ? kTexShell : kTexRim;
    [[maybe_unused]] const int last_row = (mat == SHELL ? kShellH : kRimH) - 1;
    uint32_t el = a.x * 16384 + (uint32_t)(top * 32 + 16 - a.y) * sl + up, dl = sl * 32u, w2;
    uint32_t er = top < yb ? a.x * 16384 + (uint32_t)(top * 32 + 16 - a.y) * sab + up : ebc + (uint32_t)(top - yb) * 32 * sbc, dr = (top < yb ? sab : sbc) * 32u;
    if (area < 0) { w2 = el; el = er; er = w2; w2 = dl; dl = dr; dr = w2; }
    int16_t *zp = s_z + (top - y0) * kFaceW;
    uint16_t *row = px + (top - y0) * kFaceW;
    for (int y = top; y <= bottom; y++, el += dl, er += dr, zp += kFaceW, row += kFaceW) {
        if (y == yb) { if (area > 0) er = ebc, dr = sbc * 32u; else el = ebc, dl = sbc * 32u; }
        const int xl = clampi((int32_t)el >> 19, kFaceW), xr = clampi((int32_t)er >> 19, kFaceW);
        if (xl >= xr) {
            for (int k = 0; k < values; k++) at[k] += down[k];
            continue;
        }
        int32_t z = at[0] + xl * (uint32_t)dz, u = at[1] + xl * (uint32_t)du;
        [[maybe_unused]] int32_t s = at[2] + xl * (uint32_t)ds, v = at[3] + xl * (uint32_t)dv;
        for (int k = 0; k < values; k++) at[k] += down[k];
        // 網目。値は K_CAP は bit 12 から、K_GLOW は bit 15 から、K_SOLID と K_CLOTH は半分の値を bit 0 から、K_FACE は bit 0 から
        uint32_t bw = bay_word<K>(y, xl);
        if constexpr (K == K_FLAT) {
            for (int x = xl; x < xr; x++, z += dz) {
                const int zz = z >> 9;
                if (zz < zp[x]) continue;
                zp[x] = zz;
                row[x] = flat;
            }
        } else if constexpr (K == K_SOLID) {
            for (int x = xl; x < xr; x++, z += dz, u += du, bw = rot4(bw)) {
                const int zz = z >> 9;   // 1/32 画素。頂点の z は 16 bit で、手が一番近くても 2 万ほどなので、16 bit に直さなくてよい
                if (zz < zp[x]) continue;
                zp[x] = zz;
                // モーフ中にほぼ線になった三角形では、補間値が表の余白も越える。
                const int light = (u >> 16) + (int)(bw & 15) - 4;
                row[x] = table[clampi(light, 255)];
            }
        } else if constexpr (K == K_CAP) {
            for (int x = xl; x < xr; x++, z += dz, u += du, s += ds, bw = rot4(bw)) {
                const int zz = z >> 9;
                if (zz < zp[x]) continue;
                zp[x] = zz;
                const int d = bw & 0xF000;   // 球の絵の画素の境目を、網目でぼかす
                row[x] = ball[((s - d) >> 16) * kCapStride + ((u + d) >> 16)];
            }
        } else if constexpr (K == K_GLOW) {    // 広い光は、濃さの段が見えないように網目でぼかす
            for (int x = xl; x < xr; x++, z += dz, u += du, bw = rot4(bw))
                if ((z >> 9) >= zp[x]) row[x] = blend(row[x], flat, clampi((u + (int)(bw & 0x78000)) >> 19, 32));
        } else if constexpr (K == K_BLEND) {   // 縁のぼかしとほお。z は比べるだけで書かない
            for (int x = xl; x < xr; x++, z += dz, u += du)
                if ((z >> 9) >= zp[x]) row[x] = blend(row[x], flat, clampi(u >> 19, 32));
        } else if constexpr (K == K_FACE) {
            for (int x = xl; x < xr; x++, z += dz, u += du, s += ds, bw = rot4(bw)) {
                const int zz = z >> 9;
                if (zz < zp[x]) continue;
                zp[x] = zz;
                const int d = bw & 15;         // 高さの段の境目も、網目でぼかす
                // 高さの段は、頂点の値（p_head_hood の s が 131〜1917）から 2〜30 に収まる
                row[x] = s_face[(s + (d << 12)) >> 16][1 + (((u >> 16) + (d >> 1) - 4) >> 3)];
            }
        } else {
#ifdef FACE3D_S3_CLOTH
            if (mat == SHELL) cloth_span<kShellH>(row + xl, zp + xl, xr - xl, z, u, s, v, bw, dz, du, ds, dv, tex);
            else cloth_span<kRimH>(row + xl, zp + xl, xr - xl, z, u, s, v, bw, dz, du, ds, dv, tex);
#else
            for (int x = xl; x < xr; x++, z += dz, u += du, s += ds, v += dv, bw = rot4(bw)) {
                const int zz = z >> 9;
                if (zz < zp[x]) continue;
                zp[x] = zz;
                const int pos = clampi(v >> 16, last_row) * kTexW + clampi(s >> 16, kTexW - 1);
                const int texel = tex[pos];
                const int offset = (texel + 4 * (texel & 0xf0)) * kDelta;
                const int light = (u >> 16) + (int)(bw & 15);
                row[x] = s_cloth[(offset + light) >> 3];
            }
#endif
        }
    }
}
static void (*const kFill[])(const Tri &, Rows, int, int, uint16_t *) = {fill<K_SOLID>, fill<K_CAP>, fill<K_GLOW>, fill<K_BLEND>, fill<K_FACE>, fill<K_CLOTH>, fill<K_FLAT>};

void face3d_band(int y0, int rows, uint16_t *px) {
    const int y1 = y0 + rows;
    typedef uint32_t __attribute__((may_alias)) Pair;
    for (int y = y0; y < y1; y++) {
        uint16_t *row = px + (y - y0) * kFaceW;
        uint16_t c[4];   // 240 行ぶんのグラデーションを画面の高さに伸ばす。4 画素の繰り返しなので、2 画素ずつ 32 bit で書く
        for (int x = 0; x < 4; x++) c[x] = s_bg[clampi(y * 240 / kFaceH + (kBayer[y & 3][x] >> 1), 255)], c[x] = g_rain_on ? rain_bg(c[x]) : c[x];
        Pair *const out = (Pair *)row, w0 = c[0] | (uint32_t)c[1] << 16, w1 = c[2] | (uint32_t)c[3] << 16;
        #pragma GCC unroll 8
        for (int x = 0; x < kFaceW / 2; x += 2) out[x] = w0, out[x + 1] = w1;
        if (g_rain_on) rain_row(y, row);   // 考え中の文字の雨。肩と胸、頭と手より奥
        if (!s_body || y < kBodyTop || y >= kBodyTop + kBodyRows) continue;
        const Span span = kBodySpans[y - kBodyTop];   // 頭はいつも肩と胸より手前
        const uint8_t *src = kBodyPixels + span.at;
        for (int x = 0; x < span.n; x++) row[span.x + x] = s_body_color[src[x]];
    }
    if (y1 <= s_top || y0 > s_bottom) return;
    // 辺の x は両端の間にある。頂点の横幅を外側へ丸め、奥行きを参照しうる範囲だけ消す。
    constexpr int block = kFaceW % 16 == 0 ? 16 : 4;
    const int left = clampi(s_left / (32 * block), kFaceW / block) * block;
    const int right = clampi((s_right + 32 * block - 1) / (32 * block), kFaceW / block) * block;
    if (left >= right) return;
    for (int y = std::max(s_top, y0); y < std::min(s_bottom + 1, y1); ++y) {
        Pair *dst = (Pair *)(s_z + (y - y0) * kFaceW);
        for (int x = left / 2; x < right / 2; x += block / 2)
            for (int j = 0; j < block / 2; j++) dst[x + j] = 0x80808080u;
    }
    const Rows *const rw = s_rows;   // 塗る関数を呼んでも変わらないので、手元に置いて読み直さない
    const Tri *const tr = s_t;
    const unsigned first = (unsigned)y0 << Rows::shift;
    auto hit = [&](Rows r) { return r.bits >= first && r.top() < y1; };
    for (int g = 0, n = s_nt; g * kGroup < n; g++)
        if (hit(s_group[g]))
            for (int i = g * kGroup, e = std::min(n, i + kGroup); i < e; i++)
                if (hit(rw[i])) kFill[tr[i].kind](tr[i], rw[i], y0, y1, px);
    for (int g = (kMaxTris - 1) / kGroup, end = kMaxTris - s_nb; (g + 1) * kGroup > end; g--)   // 半透明は後ろから入れてある
        if (hit(s_group[g]))
            for (int i = std::min(kMaxTris, g * kGroup + kGroup) - 1, e = std::max(end, g * kGroup); i >= e; i--)
                if (hit(rw[i])) kFill[tr[i].kind](tr[i], rw[i], y0, y1, px);
}

void face3d_changed_rows(int *y0, int *y1) {
    const int top = s_top < s_prev_top ? s_top : s_prev_top, bottom = s_bottom > s_prev_bottom ? s_bottom : s_prev_bottom;
    *y0 = s_all ? 0 : top, *y1 = s_all ? kFaceH : bottom + 1 > top ? bottom + 1 : top;   // 背景は、雨が動いたときだけ変わる
    rain_changed(y0, y1);
    s_all = false;
}

FaceStats face3d_stats() { return {s_nv, s_nt + s_nb, s_full}; }
