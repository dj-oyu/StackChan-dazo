// 頂点の変換と三角形の塗り（この部品の中だけで使う）
#pragma once
#include "face3d_data.h"

struct Vec { float x, y, z; };

static inline float clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

void raster_init();
void raster_shadow(float shadow);                   // 色の表を、暗くなるエモート（0〜1）に合わせる
void raster_flat(int mat, int r, int g, int b);     // 半透明の色（raster_shadow のあとに決める）
// 新しいフレームを始める。rot は頭の向き、scale は大きさ、y は画面での上下のずれ、body は肩と胸の絵を出すか
void raster_begin(const float rot[9], float scale, float y, bool body);
int raster_put(Vec p, float u);                     // 頂点を足して番号を返す。u は明るさか濃さ（0〜255）
int raster_copy(int v, float u);                    // 同じ位置で、u だけが違う頂点を足す
// 頭の回転を使わずに、画面の向きのままの位置 p と法線 n で頂点を足す（手に使う）。球の絵を使う素材で塗る
int raster_put_view(Vec p, Vec n);
void raster_tri(int a, int b, int c, int mat, bool both = false);   // both なら裏向きでも描く
// 部品の頂点を全部足して、最初の番号を返す。絵や 2 次元の表を使う部品は、ほかの頂点より先に足す
int raster_verts(const Part &part);
void raster_tris(const Part &part, int base);
