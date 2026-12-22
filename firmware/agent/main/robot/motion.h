// 動き: 顔のアニメと首のモーターを、1 つの定義から動かす。ESP-IDF に依存しない（PC のテスト test/host/motion_test.cpp）。
//   定義に書くのは「どこを、どんな顔で見て、首を何割使うか」だけ。動かす側は、顔と首を別々に動かさない。
//   目、頭、首の順に追いかける。首が動いた分だけ画面の頭は正面に戻るので、合わせて狙った向きになる。
//   角度は度。左右は、向かい合って見たときの右が正。上下は上が正（顔とサーボの向きの違いは、外に出すときに直す）。
#pragma once
#include <stdint.h>
#include "face3d.h"
#include "lips.h"

// 動きの番号。MOTION_TOOLS から後ろは、エージェントが名前で頼む動き（robot_motion）。足すときは、motion.cpp の表に足す
enum MotionClip { MOTION_STILL, MOTION_IDLE, MOTION_THINK, MOTION_LISTEN, MOTION_HEAR, MOTION_SPEAK, MOTION_REPLY, MOTION_SORRY, MOTION_TOOLS };
enum MotionMood { MOOD_CALM, MOOD_THINKING, MOOD_REPLYING, MOOD_SORRY };   // エージェントの様子。仕様の Mood と同じ並び
// 声の会話の段（顔の持ち主が Status のとき）。声を待っている / 声が来ている / 考えている / 喋っている
enum MotionStatus { STATUS_NONE, STATUS_LISTEN, STATUS_HEAR, STATUS_THINK, STATUS_SPEAK };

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
    MotionStatus status;      // 声の会話の段。STATUS_NONE のあいだは待機の動き
    float t;                  // clip を始めてからの秒数
    bool sg90 = false;
    bool neck_on, face_on;    // clip で首・顔を動かしてよいか（仕様の持ち主）
    MotionAxis yaw = {}, pitch = {kPitchMin, kPitchMin, kPitchMin, 0, 0, 0};
    FaceEmotion emotion;
    FaceGesture gesture = GESTURE_NONE;   // 手のしぐさ（今のキーか、動きのもの）
    FaceMark mark = MARK_NONE;            // 漫符（今のキーか、動きのもの）
    float shadow = 0;         // 暗くなるエモートの今の深さ（0..1）
    float roll = 0;           // 画面の頭の傾き（度）
    float blush = 0;          // 足している頬の赤み
    float add_roll = 0, add_blush = 0;   // 今の気持ちの動きに重ねる、頭の傾き（度）と頬の赤み
    float blink_t, blink_gap = 4;   // 前のまばたきからの秒数と、次までの秒数
    bool hood;                // ハッカーの服を着る
    float battery = 1;                // 電池の残量 0..1（頭の目盛りに出す。分からない間は満タン）
    FaceCharge charge = CHARGE_NONE;  // 目盛りに重ねる充電の印
    FaceMouth mouth = {};             // 口パク。表情の口に掛ける変形（黙っている間は 0）
    float voice = 0, quiet = 9;       // 今の声の大きさと、声が途切れてからの秒数
    Babble babble;                    // 声の大きさから作る口（声を出さないおしゃべりにも使う）
    int act = 0;                      // 声を出さずに口を動かす動き（motion.cpp の MouthAct）と、始めてからの秒数、おしゃべりの句の残り
    float act_t = 0, phrase = 0;
    uint32_t rng = 1;                 // 待機の間・まばたきを決める乱数（robot がときどきハードの乱数を種にする）
    int beat = 0;                     // 待機の今の間（motion.cpp の kBeats の番号）
    float beat_flip = 1, beat_size = 1, beat_time = 1;   // その間の左右（-1 で入れ替え）、角度と長さの倍率
};

void motion_step(Motion &m, float dt);
// 待機の動きを始める・やめる。やめると、様子の動きも残さない（頼まれた動きは最後まで続ける）
void motion_idle(Motion &m, bool on);
// 様子が変わったとき。返事と失敗は 1 回だけ動き、終わったら、そのときの様子に戻る。頼まれた動きは止めない
void motion_mood(Motion &m, MotionMood mood);
// 声の会話の段が変わったとき。段ごとの型を続ける（頼まれた動きは止めない）
void motion_status(Motion &m, MotionStatus status);
// 頼まれた動きを 1 回だけする（i は motion_name の番号）。気持ちのグループなら、その中から乱数で選ぶ（今の動きとは違うもの）
void motion_play(Motion &m, int i);
bool motion_acting(const Motion &m);   // 頼まれた動きの途中か
const char *motion_name(int i);        // 頼める名前（動作か、気持ちのグループ）。なければ nullptr
const char *motion_clip_name(const Motion &m);   // 今の動きの名前。頼める動きでなければ nullptr
// 首の向きを決め、動きの中心にする。範囲の外なら、範囲の端にする。clip が首を動かしていなければ、すぐそこへ向かう
void motion_aim(Motion &m, float yaw, float pitch);
// 首を減速して止める
void motion_stop(Motion &m);
// 声の大きさ 0..1。毎回の motion_step の前に入れる（黙っている間は 0）。声がある間は、待機の口の動きより優先する
void motion_voice(Motion &m, float level);
bool motion_lively(const Motion &m);       // 待機の動きで口を速く動かしている（顔を速く描きたい）
void motion_beat(Motion &m, int i);        // 待機の i 番目の間を、すぐ始める（試すとき）
// 今の顔（首の角度は m.yaw.neck と m.pitch.neck）
FaceInput motion_face(const Motion &m);
// サーボに送る左右の角度。サーボは、スタックちゃん自身の右（向かい合って見ると左）が正
static inline float motion_servo_yaw(const Motion &m) { return -m.yaw.neck; }
