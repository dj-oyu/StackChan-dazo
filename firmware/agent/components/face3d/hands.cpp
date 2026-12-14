// 手。腕のない、浮いたミトンの手が 2 つ。
// 形は Blender で作ったもの（tools/face3d/blender/make_hands.py が hand_model.h に書き出す）: かごの面と、骨ごとの
// 曲げ方、5 つの姿勢（開く・ゆるめる・半分・にぎる・親指を立てる）。姿勢を混ぜて骨を曲げ、点を骨に乗せて動かす。
// 位置は画面の向きの座標（右・下・手前が正、単位は頭の画素）で、頭の中心が原点。attach が 1 の部分は頭と一緒に回る
#include "hands.h"
#include "hand_model.h"
#include <math.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR   // PC のテスト
#endif

namespace {

using namespace hand_model;

constexpr float kPi = 3.14159265f;

// 片手の姿勢。side は画面の左（-1）・右（+1）。右の手が Blender の形のまま（左手の形: 指を上に、手のひらを手前に向けると
// 親指が顔の側）で、左はその鏡
struct HandPose {
    float x, y, z;            // 手全体が回る点（手のひらの中ほど、小指と手の甲の側）
    float roll, pitch, yaw;   // 指先が上を向くのが 0。roll は画面で時計回りが正
    float twist;              // 腕のひねり（指先の向きの軸で回す）。負で手のひらが顔の側（内側）へ向く。-π で手の甲が手前
    float w[kPoseCount];      // 姿勢の混ぜ方（足して 1）: 開く・ゆるめる・半分・にぎる・親指を立てる
    float attach;             // 1 なら頭と一緒に動く（顔をさわるしぐさ）
    float show;               // 0 なら画面の下へ隠れる
};
constexpr int kFields = sizeof(HandPose) / sizeof(float);

#define OPEN {1, 0, 0, 0, 0}
#define RELAXED {0, 1, 0, 0, 0}
#define FIST {0, 0, 0, 1, 0}
#define THUMBS {0, 0, 0, 0, 1}

// しぐさごとの [左, 右]。位置は ESP-Mosaico（480x480 に 1.6 倍）の画面で決めた。動き（手を振るなど）は motion で足す。手のひらをまっすぐ手前へ向けると「止まれ」「いや」の
// 手になるので、どのしぐさも腕をひねって、手のひらを内側（顔や体の側）へ向ける
constexpr HandPose kRestL = {-122, 112, 40, 0.3f, 0, 0, -1.0f, RELAXED, 0, 1}, kRestR = {122, 112, 40, -0.3f, 0, 0, -1.0f, RELAXED, 0, 1};
constexpr HandPose kHidden[2] = {{-122, 280, 40, 0.3f, 0, 0, -1.0f, RELAXED, 0, 0}, {122, 280, 40, -0.3f, 0, 0, -1.0f, RELAXED, 0, 0}};
// 片手のしぐさ（手を振る・あご・口を覆う・親指）では、役のない左手（画面の右）は出さない（ユーザー: 何もしていない手は表示しないで）
constexpr HandPose kGestures[GESTURES][2] = {
    /* NONE        */ {kHidden[0], kHidden[1]},
    /* REST        */ {kRestL, kRestR},
    /* WAVE        */ {kHidden[0], {114, 0, 64, 0.15f, 0, 0, -0.45f, OPEN, 0, 1}},
    /* CHEEKS      */ {{-116, 44, 66, -0.25f, 0, 0, -1.8f, OPEN, 1, 1}, {116, 44, 66, 0.25f, 0, 0, -1.8f, OPEN, 1, 1}},   // 指はまっすぐ
    /* BANZAI      */ {{-120, -80, 40, -0.3f, 0, 0, -0.6f, OPEN, 0, 1}, {120, -80, 40, 0.3f, 0, 0, -0.6f, OPEN, 0, 1}},
    // 空手の構え。画面の右（左手）は目の下にかかる高さで、小指の側を相手へ向け（ひねり -π/2）、上を少し手前へ倒す。
    // 画面の左（右手）はあごの下で、こぶしの上の面を斜めに相手へ見せ、脇を開くように内へ傾けて、両手で「ハ」の字に
    /* FISTS       */ {{-34, 76, 104, 0.55f, 0.75f, 0, -1.0f, FIST, 0, 1}, {106, 18, 100, -0.25f, 0.3f, 0, -1.57f, FIST, 0, 1}},
    /* CHIN        */ {kHidden[0], {26, 84, 84, -0.4f, 0.3f, 0, -2.2f, FIST, 1, 1}},   // 手の甲を手前へ（ユーザー: そのほうが自然）
    /* COVER_MOUTH */ {kHidden[0], {8, 36, 98, -1.3f, 0, 0, -2.6f, {0.7f, 0.3f, 0, 0, 0}, 1, 1}},   // 手のひらを口へ
    /* COVER_EYES  */ {{-50, -4, 106, -0.15f, 0, 0, -2.6f, OPEN, 1, 1}, {50, -4, 106, 0.15f, 0, 0, -2.6f, OPEN, 1, 1}},
    /* THUMBS_UP   */ {kHidden[0], {94, 62, 84, 1.9f, 0, -0.25f, -0.4f, THUMBS, 0, 1}},   // にぎった手を回して親指を上へ
};

// 構え（FISTS）からの突き。右手（画面の左）を相手へ打ち込み、左手（画面の右）はあごの高さへ引く。
// 突く手はこぶしの指の側を相手へ向け（上下の回り π/2）、手のひらが下を向く手前まで腕をひねる（「ハ」の字の傾きを残す）
constexpr HandPose kPunch[2] = {{-4, 26, 370, 0, 1.45f, 0.12f, -0.45f, FIST, 0, 1}, {76, 64, 52, -0.2f, 0.15f, 0, -1.57f, FIST, 0, 1}};
constexpr float kPunchCycle = 2.2f;   // 構え 1.3 秒 → 突く 0.12 秒 → 止める 0.28 秒 → 戻す 0.5 秒

// 突きの出かた（0 = 構え、1 = 突ききった）
float punch_amount(float t) {
    t = fmodf(t, kPunchCycle);
    if (t < 1.3f) return 0;
    if (t < 1.42f) { const float u = (t - 1.3f) / 0.12f; return 1 - (1 - u) * (1 - u); }   // 速く出て、伸びきって止まる
    if (t < 1.7f) return 1;
    const float u = (t - 1.7f) / 0.5f;
    return 1 - u * u * (3 - 2 * u);
}

constexpr float kMorph = 9;   // 姿勢の移り変わりの速さ（face3d.cpp の表情と同じばね）
HandPose s_hand[2] = {kHidden[0], kHidden[1]}, s_vel[2];
float s_time, s_punch_t, s_punch_on;   // 突きの時計（構えに入ってから）と、突きを効かせる量（構えに入ると 0 → 1）

// face3d.cpp と同じ: 傾き → 上下 → 左右の順に回す
void euler(float yaw, float pitch, float roll, float r[9]) {
    const float sy = sinf(yaw), cy = cosf(yaw), sp = sinf(pitch), cp = cosf(pitch), sr = sinf(roll), cr = cosf(roll);
    const float m[9] = {cy * cr - sy * sp * sr, -cy * sr - sy * sp * cr, sy * cp,
                        cp * sr, cp * cr, sp,
                        -sy * cr - cy * sp * sr, sy * sr - cy * sp * cr, cy * cp};
    for (int i = 0; i < 9; i++) r[i] = m[i];
}

Vec mul(const float r[9], Vec v) {
    return {r[0] * v.x + r[1] * v.y + r[2] * v.z, r[3] * v.x + r[4] * v.y + r[5] * v.z, r[6] * v.x + r[7] * v.y + r[8] * v.z};
}

void mul33(const float a[9], const float b[9], float out[9]) {
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) out[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j];
}

Vec add(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec sub(Vec a, Vec b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec cross(Vec a, Vec b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec unit(Vec v) {
    const float k = 1 / sqrtf(v.x * v.x + v.y * v.y + v.z * v.z + 1e-12f);
    return {v.x * k, v.y * k, v.z * k};
}
Vec vec3(const float v[3]) { return {v[0], v[1], v[2]}; }

float mix(float a, float b, float t) { return a + (b - a) * t; }

// 姿勢を w で混ぜた骨 b の回り（親からの回り。四元数を足して長さを 1 に戻す）を、行列で
void bone_turn(const float w[kPoseCount], int b, float r[9]) {
    float q[4] = {0, 0, 0, 0};
    for (int p = 0; p < kPoseCount; p++) {
        if (w[p] <= 0) continue;
        const float *s = kPose[p][b];
        const float k = q[0] * s[0] + q[1] * s[1] + q[2] * s[2] + q[3] * s[3] < 0 ? -w[p] : w[p];   // 同じ向きの側をとる
        for (int i = 0; i < 4; i++) q[i] += s[i] * k;
    }
    const float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    const float w0 = n < 1e-6f ? 1 : q[0] / n, x = n < 1e-6f ? 0 : q[1] / n, y = n < 1e-6f ? 0 : q[2] / n, z = n < 1e-6f ? 0 : q[3] / n;
    const float m[9] = {1 - 2 * (y * y + z * z), 2 * (x * y - w0 * z), 2 * (x * z + w0 * y),
                        2 * (x * y + w0 * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w0 * x),
                        2 * (x * z - w0 * y), 2 * (y * z + w0 * x), 1 - 2 * (x * x + y * y)};
    for (int i = 0; i < 9; i++) r[i] = m[i];
}

// 時間で動くしぐさ（手を振る、こぶしを振る、ばんざいの弾み、待つ手のゆれ）
HandPose motion(HandPose p, FaceGesture g, int side) {
    const float t = s_time;
    switch (g) {
    case GESTURE_REST: p.y += 3 * sinf(t * 2.1f + side); break;
    case GESTURE_WAVE:
        if (side > 0) p.roll += 0.38f * sinf(t * 2 * kPi * 2.2f), p.x += 6 * sinf(t * 2 * kPi * 2.2f);
        else p.y += 3 * sinf(t * 2.1f);
        break;
    case GESTURE_BANZAI: p.y += 7 * fabsf(sinf(t * 2 * kPi * 1.6f)); break;
    case GESTURE_FISTS: p.y += 2 * sinf(t * 2 * kPi * 1.1f + side); break;   // 構えたまま、軽く弾む
    case GESTURE_CHIN: if (side > 0) p.y += 2 * sinf(t * 2 * kPi * 1.2f); break;
    case GESTURE_THUMBS_UP: if (side > 0) p.roll += 0.06f * sinf(t * 2 * kPi * 1.5f); break;
    default: break;
    }
    return p;
}

void morph(HandPose &cur, HandPose &vel, const HandPose &want, float dt) {
    const float decay = expf(-kMorph * dt);
    float *c = &cur.x, *v = &vel.x;
    const float *w = &want.x;
    for (int i = 0; i < kFields; i++) {
        const float d = c[i] - w[i], q = v[i] + kMorph * d;
        c[i] = w[i] + (d + q * dt) * decay;
        v[i] = (v[i] - kMorph * q * dt) * decay;
    }
}

constexpr int kCuffSegs = 16, kCuffSides = 6;   // 金の手首の輪の細かさ

void draw_hand(const HandPose &h, int side, float head_yaw, float head_pitch, float head_roll, const float head_rot[9], int mat) {
    if (h.show < 0.02f || h.y > 210) return;   // 画面の下に隠れている
    // 位置と向き: attach の分だけ、頭と一緒に回す
    const Vec rel = {h.x, h.y, h.z}, turned = mul(head_rot, rel);
    const Vec at = {mix(rel.x, turned.x, h.attach), mix(rel.y, turned.y, h.attach), mix(rel.z, turned.z, h.attach)};
    float hand[9];
    euler(h.yaw + head_yaw * h.attach, h.pitch + head_pitch * h.attach, h.roll + head_roll * h.attach, hand);
    const bool mirror = side < 0;
    const float mx = mirror ? -1.0f : 1.0f;
    // ひねりは鏡に返す前の手の座標で（左右で同じ向きになる）: 指先の向き（y 軸）のまわりに回す
    const float ct = cosf(h.twist), st = sinf(h.twist);
    auto twist = [&](Vec v) { return Vec{v.x * ct + v.z * st, v.y, -v.x * st + v.z * ct}; };

    // 骨: 親から順に回して、関節の動いた先を求める（親の番号はいつも子より小さい）
    float rot[kBones][9];
    Vec head[kBones];
    float swell = 0;
    for (int p = 0; p < kPoseCount; p++) swell += h.w[p] * kPoseSwell[p];
    for (int b = 0; b < kBones; b++) {
        float turn[9];
        bone_turn(h.w, b, turn);
        const int pa = kParent[b];
        if (pa < 0) {
            for (int i = 0; i < 9; i++) rot[b][i] = turn[i];
            head[b] = vec3(kPivot[b]);
        } else {
            mul33(rot[pa], turn, rot[b]);
            head[b] = add(mul(rot[pa], sub(vec3(kPivot[b]), vec3(kPivot[pa]))), head[pa]);
        }
    }

    // 点: 親指の付け根のふくらみを足してから、骨に乗せて動かす
    EXT_RAM_BSS_ATTR static Vec pos[kVerts], nrm[kVerts];   // 内蔵 RAM はマイクと通信に回す
    for (int v = 0; v < kVerts; v++) {
        const int b = kVertBone[v];
        const Vec p = {kRest[v][0] + kSwell[v][0] * swell, kRest[v][1] + kSwell[v][1] * swell, kRest[v][2] + kSwell[v][2] * swell};
        pos[v] = add(mul(rot[b], sub(p, vec3(kPivot[b]))), head[b]);
        nrm[v] = {0, 0, 0};
    }
    // 法線: まわりの面の向き（面積の重み）を足す
    for (int f = 0; f < kFaces; f++) {
        const uint8_t *ix = kFaceIndex + kFaceStart[f];
        const int n = kFaceStart[f + 1] - kFaceStart[f];
        Vec fn = {0, 0, 0};
        for (int i = 1; i + 1 < n; i++) fn = add(fn, cross(sub(pos[ix[i]], pos[ix[0]]), sub(pos[ix[i + 1]], pos[ix[0]])));
        for (int i = 0; i < n; i++) nrm[ix[i]] = add(nrm[ix[i]], fn);
    }
    // 画面へ（左の手は x を返して鏡に。面の向きも逆になるので、三角形の順を逆に）
    EXT_RAM_BSS_ATTR static int id[kVerts];
    for (int v = 0; v < kVerts; v++) {
        const Vec q = twist(pos[v]), m = twist(unit(nrm[v]));
        const Vec p = mul(hand, {q.x * mx, q.y, q.z});
        const Vec n = mul(hand, {m.x * mx, m.y, m.z});
        id[v] = raster_put_view(add(p, at), n);
    }
    for (int f = 0; f < kFaces; f++) {
        const uint8_t *ix = kFaceIndex + kFaceStart[f];
        const int n = kFaceStart[f + 1] - kFaceStart[f];
        for (int i = 1; i + 1 < n; i++) {
            if (mirror) raster_tri(id[ix[0]], id[ix[i + 1]], id[ix[i]], mat);
            else raster_tri(id[ix[0]], id[ix[i]], id[ix[i + 1]], mat);
        }
    }

    // 手首の輪（金）。手の骨（動かない）に乗る。輪をまわる向き φ、管をまわる向き θ: (θ, φ) の順の三角形が外向き
    // 輪の角度の cos と sin は毎回同じなので初めの 1 回だけ求める（ESP32-S31 では π/4 を超える角の sinf が double の計算になり遅い）
    static float cs[kCuffSegs + kCuffSides][2];
    for (int k = cs[0][0] ? kCuffSegs + kCuffSides : 0; k < kCuffSegs + kCuffSides; k++) {
        const float a = k < kCuffSegs ? 2 * kPi * k / kCuffSegs : 2 * kPi * (k - kCuffSegs) / kCuffSides;
        cs[k][0] = cosf(a), cs[k][1] = sinf(a);
    }
    int ring[kCuffSegs][kCuffSides];
    const Vec c = vec3(kCuffCentre);
    for (int i = 0; i < kCuffSegs; i++) {
        const float cp = cs[i][0], sp = cs[i][1];
        const Vec d = unit({cp * kCuffRadius[1], 0, sp * kCuffRadius[0]});   // だ円の外向き
        const Vec mid = {c.x + cp * kCuffRadius[0], c.y, c.z + sp * kCuffRadius[1]};
        for (int j = 0; j < kCuffSides; j++) {
            const float ca = cs[kCuffSegs + j][0], sa = cs[kCuffSegs + j][1];
            const Vec n = {d.x * ca, sa, d.z * ca};
            const Vec p = {mid.x + n.x * kCuffTube, mid.y + n.y * kCuffTube, mid.z + n.z * kCuffTube};
            const Vec q = twist(p), m = twist(n);
            ring[i][j] = raster_put_view(add(mul(hand, {q.x * mx, q.y, q.z}), at), mul(hand, {m.x * mx, m.y, m.z}));
        }
    }
    for (int i = 0; i < kCuffSegs; i++)
        for (int j = 0; j < kCuffSides; j++) {
            const int i1 = (i + 1) % kCuffSegs, j1 = (j + 1) % kCuffSides;
            const int a = ring[i][j], b = ring[i][j1], e = ring[i1][j], d = ring[i1][j1];
            if (mirror) raster_tri(a, e, b, BRONZE), raster_tri(b, e, d, BRONZE);
            else raster_tri(a, b, e, BRONZE), raster_tri(b, d, e, BRONZE);
        }
}

}  // namespace

int s_hand_mat = SKIN;

void hands_draw(const FaceInput &in, float dt, float head_yaw, float head_pitch, float head_roll, const float head_rot[9]) {
    s_time = fmodf(s_time + dt, 600);
    const FaceGesture g = in.gesture < GESTURES ? in.gesture : GESTURE_NONE;
    // 突きはばねを通さずに重ねる（ばねでは速い突きがなまる）。構えから離れるときは、突きを効かせる量をすぐ 0 へ
    const bool fists = g == GESTURE_FISTS;
    s_punch_t = fists ? s_punch_t + dt : 0;
    s_punch_on = fists ? fminf(1, s_punch_on + dt * 2) : fmaxf(0, s_punch_on - dt * 6);
    const float punch = punch_amount(s_punch_t) * s_punch_on;
    for (int i = 0; i < 2; i++) {
        const int side = i ? 1 : -1;
        HandPose want = motion(kGestures[g][i], g, side);
        morph(s_hand[i], s_vel[i], want, dt);
        HandPose drawn = s_hand[i];
        if (punch > 0) {
            float *d = &drawn.x;
            const float *to = &kPunch[i].x;
            for (int k = 0; k < kFields; k++) d[k] = mix(d[k], to[k], punch);
        }
        draw_hand(drawn, side, head_yaw, head_pitch, head_roll, head_rot, s_hand_mat);
    }
}

void hands_reset() {
    s_hand[0] = kHidden[0];
    s_hand[1] = kHidden[1];
    s_vel[0] = s_vel[1] = {};
    s_time = s_punch_t = s_punch_on = 0;
}
