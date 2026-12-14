// 漫符（marks.cpp）。この部品の中だけで使う
#pragma once
#include "raster.h"

void marks_draw(FaceMark mark, float dt, bool hood);
void charge_draw(FaceCharge charge, float dt, float edge);   // 電池の目盛りに重ねる印。edge は縁のぼかしの幅
void marks_reset();
Vec face_surface(float x, float y, float lift);   // 顔の表面の点（face3d.cpp）。lift は表面から浮かせる量
