// face3d_data.cpp（tools/face3d/export_face.py が作る）の中身
#pragma once
#include "face3d.h"

// 色。RAMPS までは明るさを色に引く表、その次の 3 つは絵か 2 次元の表、B_ からは半透明（色は 1 つで、u が濃さ）
enum Mat { SKIN, LINING, IVORY, BRONZE, STEEL, LED, EYE, MOUTH, TONGUE, LASH, LINE, SHINE, RAMPS,
           SHELL = RAMPS, RIM, HOOD_FACE, kBlend, B_LINE = kBlend, B_MOUTH, B_TONGUE, B_SHINE, B_BLUSH, MATS };

struct Stop { int at, r, g, b; };
struct Ramp { int glow; Stop stops[6]; };   // glow は、暗くなるエモートでも光って残る色
extern const Ramp kRamps[RAMPS];
extern const uint8_t kCloth[9][32][3];      // [色の番号][明るさ]。0 はフードの布、1〜7 は柄（光って残る）、8 は縁の布
extern const uint8_t kHoodFace[32][32][3];  // フードの中の顔の色 [高さの段][明るさ]

// 頭と一緒に動く部品。位置と絵の位置 (s, t) は 64 倍、法線は 32767 倍
struct RigidVert { int16_t x, y, z, nx, ny, nz, s, t; };
struct Part {
    const RigidVert *verts;
    const uint16_t (*tris)[3];
    int nv, nt, mat, flat;                  // flat が 0 でなければ、明るさはその値で一定
};
extern const Part kHoodParts[], kBareParts[], kLevelParts[];   // フード姿（シェル、縁、頭、…の順）、普段の姿（頭、…）、電池の目盛り
extern const int kHoodPartCount, kBarePartCount, kLevelPartCount;
extern const float kHoodScale, kHoodY;      // フード姿での大きさと、上下のずれ

// フードの柄。1 画素は、上の 4 bit が色の番号、下の 4 bit が明暗の差。横は、折り返す軸からの距離
static constexpr int kTexW = 256, kShellH = 128, kRimH = 16;
extern const uint8_t kTexShell[], kTexRim[];

// 肩と胸の絵。1 画素は色の番号（0 は透明）。色は r, g, b, 光って残るか
struct Box { int x, y, w, h; };
extern const Box kBody;
extern const uint8_t kBodyPixels[], kBodyColors[][4];
extern const int kBodyColorCount;

// 表情。tools/face3d/face_design.py の POSES と同じ
struct Pose {
    float top, bottom;        // 目の上下の曲線の大きさ（1 で丸く開く。bottom が負なら山の形）
    float slant;              // まぶたの傾き（正で内側が下がる = 怒り）
    float brow_y, brow_tilt;  // 眉の高さ（上が負）と傾き（正で内側が下がる）
    float smile;              // 口角（正で上がる）
    float mouth_w, mouth_x;   // 口の幅と横のずれ
    float blush;              // ほおの濃さ
    float tilt;               // 頭の傾き
    float asym;               // 左右の目と眉の差（正なら右目が細く、左の眉が上がる）
    float mouth_y, mouth_tilt;
};
extern const Pose kPoses[FACE_EMOTIONS];
