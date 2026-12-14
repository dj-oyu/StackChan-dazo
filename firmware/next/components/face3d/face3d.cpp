#include "raster.h"
#include "hands.h"
#include "marks.h"
#include "rain.h"
#include <math.h>

// 頭: |x/a|^3 + |y/b|^3 + (z/c)^2 = 1。正面の z が平方根 1 回で出るので、目や口を表面に貼るのが軽い。
// 顔の部品の式は tools/face3d/face_design.py と同じ（番号は、そのファイルの NUMBERS）
static constexpr float kA = 112, kB = 84, kC = 78, kPi = 3.14159265f;
static constexpr int kCols = 12;
static float s_t[kCols + 1], s_r[kCols + 1];   // 列ごとの横の位置（−1〜1）と、円の高さ（0〜1）

// 顔に貼る形は、どれも 3 点ずつの列を横に並べたもの（上の線・真ん中・下の線）。lift は表面から浮かせる量
struct Dot { float x, y, lift; };
struct Strip { Dot p[kCols + 1][3]; };

static Pose s_pose, s_pose_v;         // 今の表情の値と、その変わる速さ
static constexpr float kMorph = 13;   // 表情の移り変わりの速さ。約 5 / kMorph 秒（0.4 秒）で移りきる
static float s_time, s_edge;  // s_edge は、縁のぼかしの幅（画面で 0.9 画素）

static Vec on_face(Dot d) {
    float ax = fabsf(d.x) * (1 / kA), ay = fabsf(d.y) * (1 / kB), k = 1 - ax * ax * ax - ay * ay * ay;   // 割り算は遅いので、逆数を掛ける
    return {d.x, d.y, (k > 0 ? kC * sqrtf(k) : 0) + d.lift};
}

Vec face_surface(float x, float y, float lift) { return on_face({x, y, lift}); }

// 上下の線の間が want より細ければ、真ん中から広げる
static void widen(float &y0, float &y1, float want) {
    if (y1 - y0 >= want) return;
    float m = (y0 + y1) * 0.5f;
    y0 = m - want * 0.5f;
    y1 = m + want * 0.5f;
}

// 形を描き、上下の縁に透明度 1→0 の細い帯を付けてぎざぎざを消す。色の位置は、上の線が u0、下の線が u1。
// step が 2 なら真ん中の行を使わない（色も浮きもほぼ直線の形は、三角形を半分にしても絵が変わらない）。edge は縁の濃さ（半透明の形を薄く出すとき）
static void draw(const Strip &s, int cols, int mat, int edge_mat, float u0, float u1, int step = 2, float edge = 255) {
    int id[kCols + 1][3], in[kCols + 1][2], out[kCols + 1][2];
    for (int i = 0; i <= cols; i++) {
        Vec at[3];   // 表面の位置。縁の帯にも使う
        for (int j = 0; j < 3; j += step) id[i][j] = raster_put(at[j] = on_face(s.p[i][j]), u0 + (u1 - u0) * j * 0.5f);
        for (int j = 0; j < 2; j++) {
            Vec v = at[j * 2];
            v.y += j ? s_edge : -s_edge;
            out[i][j] = raster_put(v, 0);
            in[i][j] = raster_copy(id[i][j * 2], edge);
        }
    }
    for (int i = 0; i < cols; i++) {
        for (int j = 0; j < 2; j += step) {   // 口角のように折り返した所は、裏向きになっても描く
            raster_tri(id[i][j], id[i + 1][j], id[i + 1][j + step], mat, true);
            raster_tri(id[i][j], id[i + 1][j + step], id[i][j + step], mat, true);
        }
        raster_tri(out[i][0], out[i + 1][0], in[i + 1][0], edge_mat);
        raster_tri(out[i][0], in[i + 1][0], in[i][0], edge_mat);
        raster_tri(in[i][1], in[i + 1][1], out[i + 1][1], edge_mat);
        raster_tri(in[i][1], out[i + 1][1], out[i][1], edge_mat);
    }
}

// 上下の曲線（高さ × r + 傾き × t）で囲んだ形。thick は一番細いときの太さ
struct Curve { float height, tilt; };
static void shape(Strip &s, int cols, float cx, float cy, float hw, Curve top, Curve bottom, float thick, float lift, float dome) {
    for (int i = 0; i <= cols; i++) {
        float t = s_t[i * kCols / cols], r = s_r[i * kCols / cols];
        float y0 = top.height * r + top.tilt * t, y1 = bottom.height * r + bottom.tilt * t;
        widen(y0, y1, thick * (0.25f + 0.75f * sqrtf(r)));
        for (int j = 0; j < 3; j++)
            s.p[i][j] = {cx + hw * t, cy + y0 + (y1 - y0) * j * 0.5f, lift + (j == 1 ? dome * r : 0)};
    }
}

// ---------- 目 ----------
// 上まぶたの線（24 番）。目との間に残る細いすき間も含めて決めた形なので、埋めない。
// 笑い目になるにつれて、線と直角に太さが付いた 1 本の線（52 番）に変わる。smile は 0〜1
static void draw_lash(const Strip &eye, float cx, float cy, float hw, float arch, float tilt, int side, float smile) {
    Strip s;
    for (int i = 0; i <= kCols; i++) {
        float t = s_t[i], r = s_r[i], u = side * t, e = r < 0.25f ? r * 4 : 1;
        float h = (1 + u) * 0.5f, y0 = eye.p[i][0].y;
        float w = 1.2f * e + 7.5f * h * sqrtf(h > 0 ? h : 0) * e;
        float x = cx + (hw + (u > 0 ? 1.5f : 0)) * t, lo = y0 - w, hi = y0 + (w < 1 ? w : 1);
        for (int j = 0; j < 3; j++) s.p[i][j] = {x, lo + (hi - lo) * j * 0.5f, 3.6f};
        if (smile <= 0) continue;
        static constexpr float kEase = 0.04f;   // 下にある閉じた目の端が隠れるように、少しだけ先まで延ばす
        float total = kPi * (hw - arch) * 0.5f, at = 0.1f * i / kCols + 0.45f * (1 + t);   // t は −cos
        float a = (kPi + 2 * kEase) * at - kEase, sa = sinf(a), ca = cosf(a), v = clamp(side > 0 ? at : 1 - at, 0, 1);
        float half = (3 + 6.5f * powf(fmaxf(0, sinf(kPi * powf(v, 1.8f))), 1.3f)) * 0.5f;   // 目じり寄りの肩が太い
        float end = fminf(at, 1 - at) * total;
        if (end < half) half = sqrtf(fmaxf(0, half * half - (half - end) * (half - end)));   // 両端は丸くする
        float nx = ca * arch, ny = -sa * hw, k = half / sqrtf(nx * nx + ny * ny);
        for (int j = 0; j < 3; j++) {
            Dot d = {cx - hw * ca + nx * k * (1 - j), cy + arch * sa - tilt * ca + ny * k * (1 - j), 3.6f + (j == 1 ? 5.4f * fmaxf(0, sa) : 0)};
            Dot &p = s.p[i][j];
            p = {p.x + (d.x - p.x) * smile, p.y + (d.y - p.y) * smile, p.lift + (d.lift - p.lift) * smile};
        }
    }
    draw(s, kCols, LASH, B_LINE, 0, 0);
}

// 目や口の開きが同じ間は列ごとのべき乗も同じ。左右で開きが違う表情もある。
struct Profile {
    float exponent = -1, height[kCols + 1];
    const float *get(float e) {
        if (exponent != e) {
            exponent = e;
            for (int i = 0; i <= kCols; i++) height[i] = powf(s_r[i], e);
        }
        return height;
    }
};

static void draw_eye(int side, const FaceInput &in) {
    const Pose &p = s_pose;
    const float lean = p.asym * side, open = 1 - in.blink, ry = 27 * (1 - lean * (lean > 0 ? 0.32f : 0.1f)), slant = -p.slant * side;
    const float top = -ry * p.top * open + 9 * (1 - open), bottom = ry * p.bottom * open + 12 * (1 - open), height = bottom - top;
    const float ex = side * 47 + in.gaze_x * 11, ey = -2 + in.gaze_y * 8;
    const float g = clamp((height - 9) / 26, 0, 1);           // 目が細くなるにつれて 0 になる
    const float egg = g * clamp(p.top * 1.2f, 0, 1);          // 瞳の下ぶくれ。目を閉じたときと眠い目では 0
    const float low = 6.5f * egg, hw = 21 + 1.5f * egg;       // 一番太いところを、中心より low だけ下げる
    static Profile upper[2], lower[2];
    const float *up = upper[side > 0].get(1 + 0.05f * egg);
    const float *down = lower[side > 0].get(1 - 0.14f * egg);
    Strip s;
    for (int i = 0; i <= kCols; i++) {
        float t = s_t[i], r = s_r[i];
        float y0 = (top - low) * up[i] + low + slant * t;
        float y1 = (bottom - low) * down[i] + low + slant * 0.2f * t;
        widen(y0, y1, 5.5f * (0.25f + 0.75f * sqrtf(r)));
        for (int j = 0; j < 3; j++) s.p[i][j] = {ex + hw * t, ey + y0 + (y1 - y0) * j * 0.5f, 3 + (j == 1 ? 5 * r : 0)};
    }
    draw(s, kCols, EYE, B_LINE, 10, 10 + 215 * clamp((height - 5) / 16, 0, 1), 1);   // 閉じるにつれて、青が消えて 1 本の線になる
    const float arch = (top + bottom) * 0.5f, closed = clamp((9 - height) / 5, 0, 1);
    draw_lash(s, ex, ey, hw, arch, slant * 0.6f, side, closed * clamp(-arch / 8, 0, 1));

    if (g > 0) {   // 光の点は、視線で少しずらす（奥行きに見える）。まぶたが傾いているときは、大きいほうを小さくして低い側へ寄せる
        const float px = -in.gaze_x * 2.5f, hy = ey + arch - in.gaze_y * 2, big = g * clamp(1 - fabsf(slant) / 22, 0, 1);
        shape(s, kCols / 2, ex - 6 * big + slant * 0.5f + px, hy - 7 * g + fabsf(slant) * 0.35f, 6.5f * big,
              {-7.5f * big, 0}, {7.5f * big, 0}, 0, 9.5f, 0);
        draw(s, kCols / 2, SHINE, B_SHINE, 0, 0);
        shape(s, kCols / 2, ex + 8 + px, hy + 11 * g, 3 * g, {-3 * g, 0}, {3 * g, 0}, 0, 9.5f, 0);
        draw(s, kCols / 2, SHINE, B_SHINE, 0, 0);
    }
    const float brow = p.brow_y - (lean < 0 ? -8 * lean : 0), tilt = -p.brow_tilt * side;
    shape(s, kCols / 2, side * 47 + in.gaze_x * 5.5f, -41 + brow + in.gaze_y * 3.2f, 16, {-5, tilt}, {-1, tilt}, 4, 2.5f, 1);
    draw(s, kCols / 2, LINE, B_LINE, 0, 0);
}

// ---------- 口とほお ----------
static float ease(float v) { return v = clamp(v, 0, 1), v * v * (3 - 2 * v); }

// 上の線はゆるく、下の線は深い U 字（51 番など）。笑った口は、開くにつれて口角を丸くふくらませて内側へ曲げる
static void draw_mouth(const FaceInput &in) {
    const Pose &p = s_pose;
    const FaceMouth &m = in.mouth;   // 口パクの変形。表情の口（p）のどれにも、同じ式で掛ける（mouth.h）
    const float open = clamp(m.open, 0, 1), round = clamp(m.round, 0, 1), press = clamp(m.press, 0, 1);
    const float wide = clamp(m.wide, -1, 1), w0 = p.mouth_w * (1 - 0.22f * open), closed = 1 - 0.6f * open;
    const float w = w0 + (wide > 0 ? fminf(0.55f * w0, 8) : w0 - fminf(0.45f * w0, 9)) * wide;   // 大きな口は、引いても目の下まで伸ばさず、すぼめるときはしっかりすぼめる
    const float opening = 20 * open + (p.smile > 8 ? (p.smile - 8) * 5.5f * closed * (1 - press) : 0);
    const float cx = p.mouth_x + in.gaze_x * 5, cy = p.mouth_y + in.gaze_y * 4 - p.smile * 0.5f;
    const float up = 0.5f * opening * round;   // 丸い口は、上の線も同じだけふくらむ
    const float curl = clamp(opening / 8, 0, 1), flat = 1 - 0.75f * round;
    // 口角をきつく巻き上げた「アヒル口」は、かわいい印象がとても強いので、笑っている表情だけにする（ふつうの顔はほぼ真っすぐな上の線）。
    // への字の表情は逆に、開く分の半分近くを上へ広げて、口角の下がった山形の口にする
    // 縦長に開いた口（縦横比で決まる「とんがりコーン」）も、口角を持ち上げすぎないほうがかわいいので、巻き上げと上の線のくぼみを弱める
    const float cone = ease((opening / (2 * w) - 0.5f) / 0.35f) * (1 - round);
    const float cute = ease((p.smile - 4) / 5) * (1 - 0.8f * cone), frown = clamp(-p.smile / 5, 0, 1) * (1 - round), arch = 0.45f * opening * frown;
    const float smile = p.smile * closed;
    const float top = p.smile < 0 ? p.smile * flat - arch : (smile + (p.smile * 0.35f * (1 - 0.6f * cone) - smile) * curl) * flat;
    const float low = p.smile * flat + opening - up - arch;
    const float rho = fminf(4, w * 0.17f), lift = 4.2f * curl * (1 - round) * cute;
    static Profile lip;
    const float bow = frown * curl, power = (1 - 0.28f * curl * (1 - round)) * (1 - bow) + 2 * bow;
    const float *curve = lip.get(power);
    auto upper = [&](float r) { return top * (r * r + (r - r * r) * bow) - up * r; };   // 口角の巻きを除いた、上の線
    const float show = clamp(m.teeth, 0, 1), bite = fminf(show * (0.3f + 0.45f * show) * opening, 7) * (1 - 0.7f * frown * open);   // 上の歯の高さ。悲しい口や怒った口を大きく開けるときは控えめ
    auto bitten = [&](float u) { return bite * clamp((1 - fabsf(u) / 0.86f) * 4, 0, 1); };   // 歯は口角の手前で終わる
    Strip s, teeth;
    for (int i = 0; i <= kCols; i++) {
        float t = s_t[i], r = s_r[i], a = w * fabsf(t), bump;
        if (a > w - rho) {   // 口角の外側は円、内側はなだらかに上の線へつながる
            float q = (a - w + rho) / rho;
            bump = lift * sqrtf(fmaxf(0, 1 - q * q));
        } else {
            float f = clamp(1 - (w - rho - a) / (2.4f * rho), 0, 1);
            bump = lift * f * f * (3 - 2 * f);
        }
        float x1 = w * t, x0 = x1 - (fabsf(t) > 0.01f ? copysignf(0.45f * bump, t) : 0);
        float y0 = upper(r) - bump, y1 = low * curve[i];
        widen(y0, y1, 3.6f * (0.25f + 0.75f * sqrtf(r)) * (1 - curl));
        for (int j = 0; j < 3; j++) {
            float x = x0 + (x1 - x0) * j * 0.5f;
            s.p[i][j] = {cx + x, cy + y0 + (y1 - y0) * j * 0.5f + p.mouth_tilt * x / w, 3};
        }
        if (bite <= 0) continue;
        const float u = 0.86f * t, d = fminf(bitten(u), 0.8f * (y1 - y0)), yt = upper(sqrtf(1 - u * u)) + 0.6f + bow;   // 口からはみ出さず、上の唇の線を残す
        for (int j = 0; j < 3; j++) teeth.p[i][j] = {cx + w * u, cy + yt + fmaxf(d, 0) * j * 0.5f + p.mouth_tilt * u, 4};
    }
    const Stop *c = kRamps[MOUTH].stops;   // 閉じた口の線の色から、開くにつれて口の中の色に変わる（色の表の前半がその移り変わり）
    raster_flat(B_MOUTH, (int)(c[0].r + (c[1].r - c[0].r) * curl), (int)(c[0].g + (c[1].g - c[0].g) * curl),
                (int)(c[0].b + (c[1].b - c[0].b) * curl));
    draw(s, kCols, MOUTH, B_MOUTH, 128 * curl, 255 * curl);
    if (bite > 0) {
        const float ink = 255 * clamp((bite - 1.2f) / 0.2f, 0, 1);   // 細い灰色の線に見える薄さでは出さない
        draw(teeth, kCols, B_TEETH, B_TEETH, ink, ink, 2, ink);
    }
    // 舌。黙って笑う口では、出はじめが小さい。話す口では、幅は変えずに下の唇の裏からせり上がる（小さな点の舌にしない）。
    // 上げた舌（ら・た行）は、前歯のすぐ裏まで。歯は必ず舌より手前なので、歯の下の縁より上と、唇の外には出さない
    const float talk = clamp(open * 5, 0, 1), raise = clamp(m.tongue, 0, 1);
    const float h = ((opening - bite - 4 - 4 * press) * 0.5f) * (1 - raise) + 0.85f * (opening - bite) * raise;
    const float grown = clamp(h / 4, 0, 1), k = grown + (1 - grown) * talk, out = 1 - (1 - clamp((h - 1) / 2.5f, 0, 1)) * talk;
    if (k <= 0 || h <= 0 || out <= 0) return;
    const float lean = p.mouth_tilt * 0.6f * k, floor = low * (low > 0 ? 0.75f : 1) - 2 * (1 - bow);
    const float hw = 0.6f * k, sink = (1 - out) * (h + 4 + 0.25f * fmaxf(low, 0));   // 沈みきると、全部が唇の裏に隠れる
    shape(s, kCols, cx, cy + floor + sink, w * hw, {-h, lean}, {fmaxf(low, 0) * 0.22f * k + 2 * bow, lean}, 0, 5, 2);
    static constexpr float kTongueMin = 45;   // 見える面積がこれより小さい舌は描かない（顔の座標で、1 はほぼ 1 画素）。点やすじに見えて、舌に見えない
    float area = 0;
    for (int i = 0; i <= kCols; i++) {
        float &y0 = s.p[i][0].y, &y1 = s.p[i][2].y;
        if (talk > 0) {
            const float u = hw * s_t[i], r = sqrtf(1 - u * u), base = cy + p.mouth_tilt * u;
            const float over = base + upper(r) + (bite > 0 ? bitten(u) + 1.4f + bow : 0.8f), under = fmaxf(over, base + low * powf(r, power) - 0.6f);
            y0 += (clamp(y0, over, under) - y0) * talk, y1 += (clamp(y1, over, under) - y1) * talk;
            s.p[i][1].y = (y0 + y1) * 0.5f;
        }
        if (i > 0) area += (s.p[i][0].x - s.p[i - 1][0].x) * (y1 - y0 + s.p[i - 1][2].y - s.p[i - 1][0].y) * 0.5f;
    }
    if (area < kTongueMin * talk) return;
    draw(s, kCols, TONGUE, B_TONGUE, 0, 255, 2, 255 * (1 - talk * (1 - clamp(area / kTongueMin - 1, 0, 1))));   // 消える手前では、縁から薄くする
}

static void draw_blush(int side, const FaceInput &in) {   // 全体がぼけた形。真ん中が濃く、外へ向かって透明になる
    const int cols = kCols / 2;
    int id[kCols / 2 + 1][3];
    for (int i = 0; i <= cols; i++)
        for (int j = 0; j < 3; j++) {
            const bool core = j == 1 && i > 0 && i < cols;
            Dot d = {side * 76 + in.gaze_x * 5 + (core ? 0.5f : 16.5f) * s_t[i * 2], 28 + in.gaze_y * 3 + 14 * s_r[i * 2] * (j - 1), 2};
            id[i][j] = raster_put(on_face(d), core ? fminf(255, 190 * (s_pose.blush + clamp(in.blush, 0, 1))) : 0);
        }
    for (int i = 0; i < cols; i++)
        for (int j = 0; j < 2; j++) {
            raster_tri(id[i][j], id[i + 1][j], id[i + 1][j + 1], B_BLUSH, true);
            raster_tri(id[i][j], id[i + 1][j + 1], id[i][j + 1], B_BLUSH, true);
        }
}

// 暗いときに、瞳の光が顔に映る（61 番）。外へ向かって薄くなる輪を、目のまわりに重ねる。目は手前にあるので隠れない
static void draw_glow(int side, const FaceInput &in, float power) {
    static constexpr int kAround = 16, kRings = 4;
    static constexpr float kSize[kRings] = {0.55f, 0.85f, 1.2f, 1.7f}, kPower[kRings] = {150, 105, 42, 0};
    int id[kRings][kAround];
    const float cx = side * 47 + in.gaze_x * 11, cy = 4 + in.gaze_y * 8;
    const int mid = raster_put(on_face({cx, cy, 1.2f}), kPower[0] * power);
    for (int i = 0; i < kAround; i++) {
        const float a = 2 * kPi * i / kAround, x = cosf(a) * 30, y = sinf(a) * 34;
        for (int r = 0; r < kRings; r++) id[r][i] = raster_put(on_face({cx + x * kSize[r], cy + y * kSize[r], 1.2f}), kPower[r] * power);
    }
    for (int i = 0; i < kAround; i++) {
        const int j = (i + 1) % kAround;
        raster_tri(mid, id[0][i], id[0][j], B_GLOW, true);
        for (int r = 0; r + 1 < kRings; r++) {
            raster_tri(id[r][i], id[r + 1][i], id[r + 1][j], B_GLOW, true);
            raster_tri(id[r][i], id[r + 1][j], id[r][j], B_GLOW, true);
        }
    }
}

// ---------- 1 フレーム ----------
void face3d_init() {
    for (int i = 0; i <= kCols; i++) {
        s_t[i] = -cosf(kPi * i / kCols);
        s_r[i] = i == 0 || i == kCols ? 0 : sinf(kPi * i / kCols);
    }
    s_pose = kPoses[FACE_NEUTRAL];
    s_pose_v = {};
    s_time = 0;
    raster_init();
    hands_reset();
    marks_reset();
    rain_reset();
}

// 表情のモーフ: 全部の値を、行きすぎないばね（臨界減衰）で目標に寄せる。位置も速さも続いているので、
// 移り変わりの途中で次の表情に変わっても、なめらかにつながる。式は厳密解なので、fps が変わっても同じ動き
static void morph(const Pose &target, float dt) {
    const float decay = expf(-kMorph * dt);
    float *cur = (float *)&s_pose, *vel = (float *)&s_pose_v;
    const float *want = (const float *)&target;
    for (unsigned i = 0; i < sizeof(Pose) / sizeof(float); i++) {
        float d = cur[i] - want[i], w = vel[i] + kMorph * d;
        cur[i] = want[i] + (d + w * dt) * decay;
        vel[i] = (vel[i] - kMorph * w * dt) * decay;
    }
}

static FaceInput s_in;                     // 前の face3d_update の入力と、口の掛かる行（face3d_mouth）
static int s_mouth_y0, s_mouth_y1;

// 口は、頂点と三角形の決まった場所（raster_slot）に作る。again なら、ほかは前のフレームのままで口だけを作り直す
static void mouth(bool again) {
    raster_slot(again);
    const int first = face3d_stats().vertices;
    draw_mouth(s_in);
    raster_rows(first, &s_mouth_y0, &s_mouth_y1);
    raster_slot_end(again);
}

void face3d_mouth(const FaceMouth &m, int *y0, int *y1) {
    const int top = s_mouth_y0, bottom = s_mouth_y1;
    s_in.mouth = m;
    mouth(true);
    *y0 = top < s_mouth_y0 ? top : s_mouth_y0, *y1 = bottom > s_mouth_y1 ? bottom : s_mouth_y1;
}

void face3d_update(const FaceInput &in, float dt) {
    static constexpr float kBreath = 2.1f;   // 呼吸の速さ（ラジアン / 秒）
    s_time = fmodf(s_time + dt, 2 * kPi / kBreath);
    s_in = in;
    morph(kPoses[in.emotion], dt);
    rain_update(clamp(in.think, 0, 1), in.hood, dt);

    const float roll = in.roll + s_pose.tilt, sy = sinf(in.yaw), cy = cosf(in.yaw);
    const float sp = sinf(in.pitch), cp = cosf(in.pitch), sr = sinf(roll), cr = cosf(roll);
    const float rot[9] = {cy * cr - sy * sp * sr, -cy * sr - sy * sp * cr, sy * cp,   // 傾き → 上下 → 左右の順に回す（Blender と同じ）
                          cp * sr, cp * cr, sp,
                          -sy * cr - cy * sp * sr, sy * sr - cy * sp * cr, cy * cp};
    const float scale = in.hood ? kHoodScale : 1;
    raster_begin(rot, scale, (in.hood ? kHoodY : 0) + sinf(s_time * kBreath) * 1.8f * scale, in.hood);
    s_edge = 0.9f / (scale * kFaceScale);

    raster_shadow(clamp(in.shadow, 0, 1));
    raster_flat(B_GLOW, 24, 190, 255);
    raster_flat(B_LINE, 34, 24, 56);
    raster_flat(B_TONGUE, 246, 130, 130);
    raster_flat(B_SHINE, 255, 255, 255);
    raster_flat(B_BLUSH, 255, 110, 120);
    raster_flat(B_SWEAT, 150, 215, 255);
    raster_flat(B_RED, 235, 45, 60);
    raster_flat(B_HEART, 255, 80, 130);
    raster_flat(B_BOLT, 255, 214, 40);
    raster_flat(B_TEETH, 255, 250, 242);

    hands_draw(in, dt, in.yaw, in.pitch, roll, rot);   // 手は顔より手前にあることが多いので、先に塗る

    // 手前にあるものから描くと、隠れる画素を塗らずに済む（フード、縁、目や口、頭、電池、フードの内側の順）
    const Part *parts = in.hood ? kHoodParts : kBareParts;
    const int count = in.hood ? kHoodPartCount : kBarePartCount, front = in.hood ? 2 : 0;
    // 普段の頭は正面に近いほど奥の輪がすべて裏向きになる。境界は export_face.py で検査。
    // 頂点変換と三角形の生成を同じ輪で止める。元の部品表は変更しない。
    Part head = parts[0];
    Block blocks[2];
    if (!in.hood) {
        blocks[0] = head.blocks[0];
        blocks[1] = head.blocks[1];
        const float z = rot[8];
        blocks[1].rows = z >= 0.999f ? 7 : z >= 0.98f ? 8 : z >= 0.95f ? 9 : z >= 0.91f ? 10 : 11;
        head.blocks = blocks;
        head.nv = blocks[1].first + blocks[1].rows * blocks[1].cols;
    }
    int base[8];
    for (int i = 0; i < count; i++) base[i] = raster_verts(i == 0 ? head : parts[i]);
    for (int i = 0; i < front; i++) raster_tris(parts[i], base[i]);
    for (int side = -1; side <= 1; side += 2) {
        draw_blush(side, in);
        draw_eye(side, in);
    }
    mouth(false);
    marks_draw(in.mark, dt, in.hood);   // 半透明は、あとから足したものが上に重なる（照れ線を頬の赤みの上に）
    charge_draw(in.charge, dt, s_edge);
    if (in.shadow > 0.02f && in.blink < 1) {   // 呼吸 1 回の間に、3 回ゆれる
        const float power = clamp(in.shadow * 1.15f, 0, 1) * (1 - in.blink) * (0.9f + 0.1f * sinf(s_time * kBreath * 3));
        for (int side = -1; side <= 1; side += 2) draw_glow(side, in, power);
    }
    for (int i = front; i < count; i++) raster_tris(i == 0 ? head : parts[i], base[i]);
    for (int i = 0; i < kLevelPartCount; i++)
        if (in.battery * kLevelPartCount - i >= 0.01f) raster_tris(kLevelParts[i], raster_verts(kLevelParts[i]));
}
