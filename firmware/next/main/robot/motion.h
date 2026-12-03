// 動き: 顔のアニメと首のモーターを、1 つの定義から動かす。ESP-IDF に依存しない（PC のテスト test/host/motion_test.cpp）。
//   定義に書くのは「どこを、どんな顔で見て、首を何割使うか」だけ。動かす側は、顔と首を別々に動かさない。
//   目、頭、首の順に追いかける。首が動いた分だけ画面の頭は正面に戻るので、合わせて狙った向きになる。
//   角度は度。左右は、向かい合って見たときの右が正。上下は上が正（顔とサーボの向きの違いは、外に出すときに直す）。
#pragma once
#include <stdint.h>
#include "face3d.h"

// 動きの番号。MOTION_TOOLS から後ろは、エージェントが名前で頼む動き（robot_motion）。足すときは、motion.cpp の表に足す
enum MotionClip { MOTION_STILL, MOTION_IDLE, MOTION_THINK, MOTION_REPLY, MOTION_SORRY, MOTION_TOOLS };
enum MotionMood { MOOD_CALM, MOOD_THINKING, MOOD_REPLYING, MOOD_SORRY };   // エージェントの様子。仕様の Mood と同じ並び

// 首の範囲。実機では真ん中から約 12 度のところで止まり、それより下を目標にすると押し続けて負荷がかかる（12/1 に実測）
static constexpr float kYawMax = 90, kPitchMin = 14, kPitchMax = 30;
static constexpr float kFaceMax = 25;   // 画面の頭を回す角度の上限

struct MotionAxis {
    float aim;         // 動きの中心（スマホで決めた首の向き）
    float goal;        // 首の行き先
    float neck, vel;   // 首の今の角度（指令の値）と速さ
    float head, eye;   // 画面の頭と目の、首から見た角度
};
struct Motion {
    int clip;
    bool idle;                // 待機の動きをしてよいか
    MotionMood mood;
    float t;                  // clip を始めてからの秒数
    bool neck_on, face_on;    // clip で首・顔を動かしてよいか（仕様の持ち主）
    MotionAxis yaw = {}, pitch = {kPitchMin, kPitchMin, kPitchMin, 0, 0, 0};
    FaceEmotion emotion;
    float blink_t;
    bool hood;                // ハッカーの服を着る
    float voice = 0, mouth = 0;       // 今の声の大きさと、口の開き
    float syl_left = 0, syl_len = 1, syl_k = 1;   // 口の開け閉め 1 回分（音節のつもり）の残りと長さと大きさ
    uint32_t rng = 1;                 // 音節の長さと大きさを決める乱数
};

void motion_step(Motion &m, float dt);
// 待機の動きを始める・やめる。やめると、様子の動きも残さない（頼まれた動きは最後まで続ける）
void motion_idle(Motion &m, bool on);
// 様子が変わったとき。返事と失敗は 1 回だけ動き、終わったら、そのときの様子に戻る。頼まれた動きは止めない
void motion_mood(Motion &m, MotionMood mood);
// 頼まれた動きを 1 回だけする（i は motion_name の番号）
void motion_play(Motion &m, int i);
bool motion_acting(const Motion &m);   // 頼まれた動きの途中か
const char *motion_name(int i);        // 頼める動きの名前。なければ nullptr
// 首の向きを決め、動きの中心にする。範囲の外なら、範囲の端にする。clip が首を動かしていなければ、すぐそこへ向かう
void motion_aim(Motion &m, float yaw, float pitch);
// 読み上げの声の大きさ（0..1）。毎回の motion_step の前に入れる。黙っている間は 0
void motion_voice(Motion &m, float level);
// 首を減速して止める
void motion_stop(Motion &m);
// 今の顔（首の角度は m.yaw.neck と m.pitch.neck）
FaceInput motion_face(const Motion &m);
// サーボに送る左右の角度。サーボは、スタックちゃん自身の右（向かい合って見ると左）が正
static inline float motion_servo_yaw(const Motion &m) { return -m.yaw.neck; }
