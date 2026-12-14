// 3D の顔。ESP-IDF にも液晶にも依存しない（PC のテスト tools/face3d/render.cpp と同じものを使う）。
// 毎フレーム頂点を計算し、三角形を帯ごとの z バッファで塗る。形と色は face3d_data.cpp（ゴールデンの .blend から作る）。
#pragma once
#include <stdint.h>
#include "mouth.h"

// 画面の大きさ・頭の中心・全体の倍率はコンパイル時に変えられる（既定は CoreS3 の 320x240）。
// ESP-Mosaico（CONFIG_SC_BOARD_MOSAICO）は 480x480 に 1.6 倍で描く（CMakeLists.txt）
#ifndef FACE3D_W
#define FACE3D_W 320
#endif
#ifndef FACE3D_H
#define FACE3D_H 240
#endif
#ifndef FACE3D_CX
#define FACE3D_CX 160
#endif
#ifndef FACE3D_CY
#define FACE3D_CY 134
#endif
#ifndef FACE3D_SCALE
#define FACE3D_SCALE 1.0f
#endif
static constexpr int kFaceW = FACE3D_W, kFaceH = FACE3D_H;
static constexpr float kFaceCx = FACE3D_CX, kFaceCy = FACE3D_CY, kFaceScale = FACE3D_SCALE;
static constexpr int kFaceBandRows = 10;   // 一度に描ける行数の上限（z バッファの大きさ）

// face3d_data.cpp の kPoses と同じ並び。名前の L / R は画面の左右（口のずれる向き）
enum FaceEmotion { FACE_NEUTRAL, FACE_HAPPY, FACE_ANGRY, FACE_SAD, FACE_DOUBT, FACE_SLEEPY,
                   FACE_SMIRK_L, FACE_SMIRK_R, FACE_POUT_L, FACE_POUT_R, FACE_GRIN_L, FACE_GRIN_R, FACE_EMOTIONS };

// 手のしぐさ（hands.cpp）。NONE は手を出さない（手のない、今までの見た目）
enum FaceGesture { GESTURE_NONE, GESTURE_REST, GESTURE_WAVE, GESTURE_CHEEKS, GESTURE_BANZAI, GESTURE_FISTS,
                   GESTURE_CHIN, GESTURE_COVER_MOUTH, GESTURE_COVER_EYES, GESTURE_THUMBS_UP, GESTURES };

// 漫符（marks.cpp）。頭のまわりに浮かぶか、頬に貼る
enum FaceMark { MARK_NONE, MARK_SWEAT, MARK_ANGER, MARK_HEART, MARK_SHY, MARK_DIZZY, MARK_SLEEP, MARK_NOTE, MARKS };

// 電池の目盛りに重ねるアイコン（marks.cpp）。充電中は稲妻、満充電はチェック
enum FaceCharge { CHARGE_NONE, CHARGE_ON, CHARGE_FULL, CHARGES };

struct FaceInput {
    FaceEmotion emotion;
    float yaw, pitch, roll;   // 頭の向き（ラジアン）。右・下・右へ傾ける向きが正
    float gaze_x, gaze_y;     // 視線 -1..1（右・下が正）
    FaceMouth mouth;          // 口パクの変形（mouth.h）。表情の口に掛ける。全部 0 なら表情のまま
    float blink;              // まばたき 0..1（1 で閉じる）
    float battery;            // 頭の電池の残量 0..1（目盛りは 4 段階）
    FaceCharge charge;        // 目盛りに重ねる充電の印（0 = なし）。替えると、前のものが消えてから出てくる
    float shadow;             // 暗くなるエモート 0..1（1 でシルエット。目の光や柄は光って残り、瞳の光が顔に映る）
    bool hood;                // ハッカーの服を着る
    float blush;              // 頬の赤みを、表情の赤みに足す 0..1
    FaceGesture gesture;      // 手のしぐさ（0 = 手なし）。FISTS は構えから右手で突く
    FaceMark mark;            // 漫符（0 = なし）。替えると、前のものが消えてから出てくる
    float think;              // 考え中の背景（電脳空間の文字の雨）0..1。0 の間は何も変わらない。替えると約 0.8 秒で出る・消える
};

void face3d_init();
// 1 フレーム分の頂点を計算し、見える三角形の一覧を作る。dt は前のフレームからの秒数
void face3d_update(const FaceInput &in, float dt);
// 口だけを替える。前の face3d_update と同じ姿勢のまま頂点を作り直し、絵が変わりうる行 [*y0, *y1) を返す（ほかの行は前と同じ）。
// 1 枚を描き直すより行が少ないので、話す間だけ口を速く動かせる
void face3d_mouth(const FaceMouth &m, int *y0, int *y1);
// 上から y0 行目からの rows 行（kFaceBandRows まで）を RGB565 で描く。1 行は kFaceW 画素、px は 4 バイト境界。色はこの CPU の並び（液晶へ送るときに mu が入れ替える）
void face3d_band(int y0, int rows, uint16_t *px);

// 前の face3d_update から絵が変わりうる行 [*y0, *y1)。ほかの行は前のフレームと同じ（*y0 == *y1 なら変わらない）
void face3d_changed_rows(int *y0, int *y1);

// 考え中の背景に流す字（rain.cpp）。字の並びは jscan の jsample で文から作る（jsample.h の jsg_t）。
// face3d_update と同じタスクから呼ぶ。雨が出ていない間（think が 0 で、消えきったあと）の feed は捨てる
struct jsg;
void face3d_think_feed(const struct jsg *g, int n);     // 届いた文の字。数に応じて列が生まれ、たくさん届くほど速く降る
void face3d_think_source(const struct jsg *g, int n);   // 何も届かない間にくり返し流す字（質問の文など。256 字まで写す）
struct FaceThink { int pixels, rows; };                  // 前のフレームで雨が塗った画素の数と、前に雨が動いたときに見え方の変わった行の数
FaceThink face3d_think_stats();                          // （PC の測定用）

struct FaceStats { int vertices, triangles; bool full; };   // triangles は見える分だけ。full は入れ物が足りず絵が欠けた印
FaceStats face3d_stats();
