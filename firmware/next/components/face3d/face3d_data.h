// face3d_data.cpp（tools/face3d/export_face.py が作る）の中身
#pragma once
#include "face3d.h"

// 色。RAMPS までは明るさを色に引く表、その次の 3 つは絵か 2 次元の表、B_ からは半透明（色は 1 つで、u が濃さ）
enum Mat { SKIN, LINING, IVORY, BRONZE, STEEL, LED, EYE, MOUTH, TONGUE, LASH, LINE, SHINE, RAMPS,
           SHELL = RAMPS, RIM, HOOD_FACE, kBlend, B_LINE = kBlend, B_MOUTH, B_TONGUE, B_SHINE, B_BLUSH, B_GLOW, B_SWEAT, B_RED, B_HEART, B_BOLT, B_TEETH, MATS };

struct Stop { int at, r, g, b; };
struct Ramp { int glow; Stop stops[6]; };   // glow は、暗くなるエモートでも光って残る色
extern const Ramp kRamps[RAMPS];
extern const uint8_t kCloth[9][32][3];      // [色の番号][明るさ]。0 はフードの布、1〜7 は柄（光って残る）、8 は縁の布
extern const uint8_t kHoodFace[32][32][3];  // フードの中の顔の色 [高さの段][明るさ]

// 頭と一緒に動く部品。位置と絵の位置は 64 倍。法線は、八面体の表面に移して平らに広げた位置（中心から端までが kOct）
static constexpr int kOct = 255;
struct RigidVert { int16_t x, y; int32_t z : 14, nu : 9, nv : 9; };
struct TexPos { int16_t s, t; };
static_assert(sizeof(RigidVert) == 8, "頂点は 8 バイト");
// 三角形のつながり。頂点は規則的に並んでいるので、番号は持たずに式で作る（raster_tris）。flip なら裏向き
// rows が 0 と 1 は扇: first と、その次から並ぶ cols 個を結ぶ（1 は最後と最初も結ぶ）。2 以上は、横がつながった rows×cols の格子
struct Block { uint16_t first; uint8_t rows, cols; bool flip; };
struct Part {
    const RigidVert *verts;
    const TexPos *tex;                      // 頂点と同じ並び。絵も 2 次元の表も使わなければ nullptr
    const Block *blocks;
    int nv, nb, mat, flat;                  // flat が 0 でなければ、明るさはその値で一定
    const uint16_t *indices = nullptr;    // 別の部品の頂点を共有するときの番号
};
extern const Part kHoodParts[], kBareParts[], kLevelParts[];   // フード姿（シェル、縁、頭、…の順）、普段の姿（頭、…）、電池の目盛り
extern const int kHoodPartCount, kBarePartCount, kLevelPartCount;
extern const float kHoodScale, kHoodY;      // フード姿での大きさと、上下のずれ

// フードの柄。1 画素は、上の 4 bit が色の番号、下の 4 bit が明暗の差。横は、折り返す軸からの距離
static constexpr int kTexW = 256, kShellH = 128, kRimH = 16;
extern const uint8_t kTexShell[], kTexRim[];

// 肩と胸の絵。どの行も透明でない部分は 1 続きなので、そこだけを持つ。1 画素は色の番号。色は r, g, b, 光って残るか
struct Span { uint16_t at; uint8_t x, n; };   // kBodyPixels の at 番目から n 画素を、画面の x から描く
extern const int kBodyTop, kBodyRows;         // 1 行目の画面での位置と、行の数
extern const Span kBodySpans[];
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
