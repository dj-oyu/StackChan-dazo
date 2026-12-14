// 手（hands.cpp）。face3d の中だけで使う
#pragma once
#include "raster.h"

// 姿勢を動かし、両手の頂点と三角形を足す。頭の向き（傾きは表情の傾きを含む）と、頭の回転を渡す
void hands_draw(const FaceInput &in, float dt, float head_yaw, float head_pitch, float head_roll, const float head_rot[9]);
void hands_reset();
extern int s_hand_mat;   // 手の素材（球の絵を使う素材: SKIN / IVORY / BRONZE / STEEL）
