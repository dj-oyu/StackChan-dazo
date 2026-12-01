// 実機の face3d.cpp の塗り方を写し、絵を貼る塗りを足したもの。仕事の量と、絵を読むときのキャッシュのミスを数える。
//   lod <データのフォルダー> <段階> <向き> <day|dark> <出力.ppm> [キャッシュの組の数] [帯の行数] [何か書くと部品ごとの内訳]
// 環境変数 MIRROR=1 なら右半分、2 なら左半分の絵を、反対側にも折り返して使う
//   AXIS=-16 のように書くと、折り返す軸を頭頂からずらす（1 周は 512。負なら画面の左）
//   SWAP=1 なら、折り返した側のピンクとミントを入れ替える
//   VERTEX=1 なら、1 画素ごとではなく頂点の絵の位置を折り返す（軸が頂点の列に重なるとき。E なら AXIS は 16 の倍数）
//   SHADE=1 なら、柄と明暗を分けて持つ（柄は折り返し、明暗は縦横半分の大きさで一周分）
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

static constexpr int W = 320, H = 240;
static int env(const char *name) { return getenv(name) ? atoi(getenv(name)) : 0; }
static int BAND = 20;
static const int kMirror = env("MIRROR"), kAxis = env("AXIS"), kSwap = env("SWAP"), kShade = env("SHADE"), kVertex = env("VERTEX");
static constexpr float kEye = 620, kCx = 160, kCy = 134;
struct V { float x, y, z, u, s, t; };
struct F { int a, b, c, mat, mode, body; };
static uint16_t ramps[64][256], cloth[16][32], face[32][32];
static int nmat, nsolid;
static std::vector<uint8_t> tex[3];
static const int TW[3] = {0, 512, 512}, TH[3] = {0, 128, 16};
static std::vector<uint8_t> torso;
static int torso_w, torso_h;
static uint16_t frame[W * H];
static int16_t zb[W * 20];
static const uint8_t kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

static uint16_t rgb(int r, int g, int b) { return (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3); }

// 仕事の量
struct Work { long fills, tex_fills, rows, tex_rows, drawn, reject, blended, textured, lut2d, miss; };
static Work n, parts[16];
static long s_cross;   // VERTEX=1 で、軸をまたいだ頂点の数（0 でなければ絵が崩れる）

// キャッシュ: 32 バイト × 8 ウェイ。絵が使えるのは、32 KB のうち sets × 256 バイトとみなす
static int kSets = 128;
static std::vector<uint32_t> tags;
static void touch(uint32_t addr) {
    uint32_t line = addr >> 5, set = line % kSets, *w = &tags[set * 8], key = line + 1;
    int i = 0;
    while (i < 7 && w[i] != key) i++;
    if (w[i] != key) n.miss++;
    for (; i > 0; i--) w[i] = w[i - 1];
    w[0] = key;
}

static uint16_t blend(uint16_t dst, uint16_t src, uint32_t a) {
    uint32_t d = (dst | (uint32_t)dst << 16) & 0x07E0F81F, s = (src | (uint32_t)src << 16) & 0x07E0F81F;
    d = (d + (((s - d) * a) >> 5)) & 0x07E0F81F;
    return (uint16_t)(d | d >> 16);
}
static int iceil(float v) { return (int)ceilf(v); }
static int clampi(int v, int hi) { return v < 0 ? 0 : v > hi ? hi : v; }

struct P { float x, y, z, u, s, t; };

static void fill(const P *pt, const F &f, int y0, int y1, bool count) {
    const P *a = pt, *b = pt + 1, *c = pt + 2, *w;
    if (a->y > b->y) { w = a; a = b; b = w; }
    if (b->y > c->y) { w = b; b = c; c = w; }
    if (a->y > b->y) { w = a; a = b; b = w; }
    float bx = b->x - a->x, by = b->y - a->y, cx = c->x - a->x, cy = c->y - a->y, area = bx * cy - cx * by;
    bool textured = f.mode == 1 || f.mode == 2 || f.mode == 4;
    if (count) { n.fills++; if (f.mode) n.tex_fills++; }
    if (fabsf(area) < 1e-3f) return;
    float inv = 1 / area, gx[4], gy[4];
    float A[4] = {a->z, a->u, a->s, a->t}, B[4] = {b->z, b->u, b->s, b->t}, C[4] = {c->z, c->u, c->s, c->t};
    bool tri_left = false;
    if (kMirror && kVertex && (f.mode == 1 || f.mode == 2)) {   // 三角形全体が軸のどちら側かを決め、3 点の位置を軸からの距離に直す
        float w = (float)TW[f.mode], axis = w * 3 / 4 + kAxis, mid = (A[2] + B[2] + C[2]) / 3 - axis;
        float turn = floorf(mid / w + 0.5f) * w, *v[3] = {&A[2], &B[2], &C[2]};
        tri_left = mid - turn < 0;
        for (float *q : v) {
            float e = *q - axis - turn;
            if (tri_left ? e > 0.01f || e < -w / 2 - 0.01f : e < -0.01f || e > w / 2 + 0.01f) s_cross++;
            *q = fabsf(e);
        }
    }
    for (int k = 0; k < 4; k++) {
        gx[k] = ((B[k] - A[k]) * cy - (C[k] - A[k]) * by) * inv;
        gy[k] = ((C[k] - A[k]) * bx - (B[k] - A[k]) * cx) * inv;
    }
    float sl = cx / cy, sab = by > 0 ? bx / by : 0, sbc = c->y > b->y ? (c->x - b->x) / (c->y - b->y) : 0;
    bool long_left = area > 0;
    int top = iceil(a->y - 0.5f), bottom = iceil(c->y - 0.5f) - 1;
    if (top < y0) top = y0;
    if (bottom > y1 - 1) bottom = y1 - 1;
    for (int y = top; y <= bottom; y++) {
        if (count) { n.rows++; if (f.mode) n.tex_rows++; }
        float fy = y + 0.5f, e1 = a->x + (fy - a->y) * sl;
        float e2 = fy < b->y ? a->x + (fy - a->y) * sab : b->x + (fy - b->y) * sbc;
        int xl = iceil((long_left ? e1 : e2) - 0.5f), xr = iceil((long_left ? e2 : e1) - 0.5f);
        if (xl < 0) xl = 0;
        if (xr > W) xr = W;
        int16_t *zp = zb + (y - y0) * W;
        uint16_t *row = frame + y * W;
        const uint8_t *bay = kBayer[y & 3];
        for (int x = xl; x < xr; x++) {
            float v[4], fx = x + 0.5f - a->x, dy = fy - a->y;
            for (int k = 0; k < 4; k++) v[k] = A[k] + fx * gx[k] + dy * gy[k];
            int16_t z = (int16_t)(v[0] * 32);
            if (z < zp[x]) { if (count) n.reject++; continue; }
            if (f.mat >= nsolid) {
                if (count) n.blended++;
                row[x] = blend(row[x], ramps[f.mat][0], clampi((int)(v[1] / 8), 32));
                continue;
            }
            zp[x] = z;
            if (count) n.drawn++;
            int u = (int)v[1] + (bay[x & 3] >> 1) - 4;
            if (textured) {
                int color, d = 8;
                if (f.mode == 4) {
                    int s = (int)v[2] % torso_w, t = clampi((int)v[3], torso_h - 1);
                    color = torso[t * torso_w + (s < 0 ? s + torso_w : s)];
                } else {
                    const int w = TW[f.mode], h = TH[f.mode], t = clampi((int)v[3], h - 1);
                    int s0 = (int)floorf(v[2]) & (w - 1), s = s0, k = s0, wide = w;   // k は、詰めて置いた絵の中の横の位置。wide はその幅
                    bool flipped = false;
                    if (kMirror) {   // 軸（頭頂は w * 3 / 4）から片側の半周だけを持ち、軸からの距離 k で引く
                        int axis = w * 3 / 4 + kAxis, e = ((s0 - axis + w / 2) & (w - 1)) - w / 2;   // 0 以上なら画面の右側
                        if (kVertex) {   // もう折り返してあるので、はみ出しを止めるだけ
                            k = clampi((int)v[2], w / 2 - 1);
                            e = tri_left ? -k - 1 : k;
                            s0 = (axis + e) & (w - 1);
                        } else {
                            k = e < 0 ? -e - 1 : e;
                        }
                        wide = w / 2;
                        flipped = (e < 0) == (kMirror == 1);
                        s = (kMirror == 1 ? axis + k : axis - 1 - k) & (w - 1);
                    }
                    const std::vector<uint8_t> &img = tex[f.mode];
                    color = img[t * w + s] >> 4;
                    d = img[t * w + s] & 15;
                    if (flipped && kSwap) {
                        static const uint8_t swapped[16] = {0, 4, 5, 6, 1, 2, 3, 7, 8, 9, 10, 11, 12, 13, 14, 15};
                        color = swapped[color];
                    }
                    // 置き場所は、フードの次に縁。kShade なら、4 bit の色（折り返す）のあとに、縦横半分の 4 bit の明暗（一周分）を置く
                    uint32_t shell = wide * TH[1], rim = wide * TH[2];
                    if (kShade) d = img[(t & ~1) * w + (s0 & ~1)] & 15;
                    if (count) {
                        n.textured++;
                        uint32_t at = t * wide + k + (f.mode == 2 ? shell : 0);
                        touch(kShade ? at / 2 : at);
                        if (kShade) touch((shell + rim) / 2 + ((t / 2) * (w / 2) + s0 / 2 + (f.mode == 2 ? w * TH[1] / 4 : 0)) / 2);
                    }
                }
                row[x] = cloth[color][clampi((u + (d - 8) * 6), 255) >> 3];
            } else if (f.mode == 3) {
                if (count) n.lut2d++;
                int s = clampi((int)(v[2] + bay[x & 3] / 16.0f), 31);   // 高さの段の境目も、網目でぼかす
                row[x] = face[s][clampi(u, 255) >> 3];
            } else {
                row[x] = ramps[f.mat][clampi(u, 255)];
            }
        }
    }
}

static std::vector<uint8_t> load(const std::string &path) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) { perror(path.c_str()); exit(1); }
    std::vector<uint8_t> out;
    uint8_t buf[65536];
    for (size_t k; (k = fread(buf, 1, sizeof buf, f)) > 0;) out.insert(out.end(), buf, buf + k);
    fclose(f);
    return out;
}

int main(int argc, char **argv) {
    if (argc < 6) return 1;
    std::string dir = argv[1], lod = argv[2], view = argv[3], tag = argv[4];
    if (argc > 6) kSets = atoi(argv[6]);
    if (argc > 7) BAND = atoi(argv[7]);
    tags.assign(kSets * 8, 0);
    auto m = load(dir + "/mats_" + tag + ".bin");
    memcpy(&nmat, &m[0], 4);
    memcpy(&nsolid, &m[4], 4);
    const uint8_t *q = &m[8];
    auto take = [&](uint16_t *out, int count) { for (int i = 0; i < count; i++, q += 3) out[i] = rgb(q[0], q[1], q[2]); };
    for (int i = 0; i < nmat; i++) take(ramps[i], 256);
    take(&cloth[0][0], 512);
    take(&face[0][0], 1024);
    tex[1] = load(dir + "/tex_" + lod + "_shell.bin");
    tex[2] = load(dir + "/tex_" + lod + "_rim.bin");
    auto t = load(dir + "/torso.bin");
    memcpy(&torso_w, &t[0], 4);
    memcpy(&torso_h, &t[4], 4);
    torso.assign(t.begin() + 8, t.end());
    auto g = load(dir + "/mesh_" + lod + "_" + view + ".bin");
    int nv, nt;
    memcpy(&nv, &g[0], 4);
    memcpy(&nt, &g[4], 4);
    std::vector<V> v(nv);
    std::vector<F> tri(nt);
    memcpy(v.data(), &g[8], nv * sizeof(V));
    memcpy(tri.data(), &g[8 + nv * sizeof(V)], nt * sizeof(F));

    std::vector<P> p(nv);
    std::vector<bool> is_body(nv, false);
    for (auto &f : tri) if (f.body == 1) is_body[f.a] = is_body[f.b] = is_body[f.c] = true;
    int moving = 0;
    for (int i = 0; i < nv; i++) {
        float k = kEye / (kEye - v[i].z);
        p[i] = {kCx + v[i].x * k, kCy + v[i].y * k, v[i].z, v[i].u, v[i].s, v[i].t};
        moving += !is_body[i];
    }
    struct Item { int i, lo, hi; };
    std::vector<Item> order;   // 不透明のものを先に、半透明のものをあとに描く
    int seen = 0, kind[2] = {};
    for (int pass = 0; pass < 8; pass++)
        for (int i = 0; i < nt; i++) {
            const F &f = tri[i];
            static const int front[9] = {5, 0, 4, 3, 5, 1, 2, 6, 7};   // 手前にあるものから: フード、縁、目や口、頭、電池、内側
            int want = f.body == 1 ? 0 : f.mat >= nsolid ? 7 : front[f.body];
            if (want != pass) continue;
            const P &a = p[f.a], &b = p[f.b], &c = p[f.c];
            if ((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x) <= 0) continue;
            float lo = fminf(a.y, fminf(b.y, c.y)), hi = fmaxf(a.y, fmaxf(b.y, c.y));
            int top = iceil(lo - 0.5f), bottom = iceil(hi - 0.5f) - 1;
            if (top < 0) top = 0;
            if (bottom > H - 1) bottom = H - 1;
            if (top > bottom) continue;
            order.push_back({i, top, bottom});
            if (f.body != 1) { seen++; kind[f.mode == 1 || f.mode == 2]++; }
        }
    long sprite = 0;
    int sx0 = W, sx1 = 0, sy0 = H, sy1 = 0;
    for (int y0 = 0; y0 < H; y0 += BAND) {
        for (int y = y0; y < y0 + BAND; y++)
            for (int x = 0; x < W; x++) {   // 背景（face3d.cpp と同じ色）
                static const int S[4][4] = {{0, 38, 46, 92}, {130, 78, 84, 150}, {200, 142, 118, 176}, {255, 192, 146, 178}};
                int k = y + (kBayer[y & 3][x & 3] >> 1), s = k > 200 ? 2 : k > 130 ? 1 : 0;
                float e = (float)(k - S[s][0]) / (S[s + 1][0] - S[s][0]);
                frame[y * W + x] = rgb((int)(S[s][1] + (S[s + 1][1] - S[s][1]) * e), (int)(S[s][2] + (S[s + 1][2] - S[s][2]) * e),
                                       (int)(S[s][3] + (S[s + 1][3] - S[s][3]) * e));
            }
        memset(zb, 0x80, sizeof zb);
        bool flat = false;
        for (auto &it : order) {
            if (it.hi < y0 || it.lo >= y0 + BAND) continue;
            const F &f = tri[it.i];
            if (f.body != 1 && !flat) {   // 肩と胸は絵なので、ここで奥行きを一番奥に戻す（頭がいつも手前）
                flat = true;
                for (int y = 0; y < BAND; y++)
                    for (int x = 0; x < W; x++)
                        if (zb[y * W + x] > -32000) {
                            sprite++;
                            if (x < sx0) sx0 = x;
                            if (x > sx1) sx1 = x;
                            if (y0 + y < sy0) sy0 = y0 + y;
                            if (y0 + y > sy1) sy1 = y0 + y;
                        }
                memset(zb, 0x80, sizeof zb);
            }
            P pt[3] = {p[f.a], p[f.b], p[f.c]};
            Work before = n;
            fill(pt, f, y0, y0 + BAND, f.body != 1);
            for (int k = 0; k < 10; k++) ((long *)&parts[f.body])[k] += ((long *)&n)[k] - ((long *)&before)[k];
        }
    }
    FILE *out = fopen(argv[5], "wb");
    fprintf(out, "P6\n%d %d\n255\n", W, H);
    for (uint16_t c : frame) {
        uint8_t o[3] = {(uint8_t)((c >> 11) * 255 / 31), (uint8_t)(((c >> 5) & 63) * 255 / 63), (uint8_t)((c & 31) * 255 / 31)};
        fwrite(o, 1, 3, out);
    }
    fclose(out);
    // 段階 向き 頂点 見える三角形 うち絵 塗り 塗り(絵) 行 行(絵) 描画素 捨てた画素 半透明 絵の画素 顔の表の画素 ミス 肩の絵の画素 幅 高さ
    printf("%s %s %d %d %d %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld %d %d\n", lod.c_str(), view.c_str(), moving, seen, kind[1], n.fills,
           n.tex_fills, n.rows, n.tex_rows, n.drawn, n.reject, n.blended, n.textured, n.lut2d, n.miss, sprite, sx1 - sx0 + 1, sy1 - sy0 + 1);
    if (s_cross) fprintf(stderr, "軸をまたいだ頂点が %ld 回\n", s_cross);
    if (argc > 8)
        for (int k = 0; k < 9; k++)
            fprintf(stderr, "%s part%d 塗り %ld 行 %ld 描いた %ld 捨てた %ld 半透明 %ld\n", lod.c_str(), k, parts[k].fills, parts[k].rows,
                    parts[k].drawn, parts[k].reject, parts[k].blended);
}
