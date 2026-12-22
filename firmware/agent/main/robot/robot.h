// 首・表情と、それを動かすもの（§15.1 robot/）。首と 3D の顔は、1 つの動き（motion.h）から動かす。ほかは空実装
#pragma once
#include "robot/motion.h"

enum RobotPart { ROBOT_HEAD, ROBOT_FACE };   // 仕様の Channel と同じ並び
// 部位を動かしてよい相手。仕様の ReqSrc と同じ並び（mode が対応させる）
enum RobotDriver { DRIVER_NONE, DRIVER_REMOTE, DRIVER_TOOL, DRIVER_STATUS, DRIVER_TRACKER, DRIVER_IDLE_ANIM, DRIVER_BEAT };

void robot_tracker(bool on);
void robot_idle_motion(bool on);
void robot_sg90();   // 首が SG90（ESP-Mosaico）。待機では、見回すときだけ首を使う
void robot_beat(bool on);
void robot_give(RobotPart part, RobotDriver driver);
void robot_mood(MotionMood mood);   // エージェントの様子を、待機の動きに出す
void robot_status(MotionStatus status);   // 声の会話の段を顔に出す（顔の持ち主が Status の間。ほかに渡ると STATUS_NONE に戻る）
void robot_play(int i);             // エージェントに頼まれた動き（motion_name の番号）を 1 回する
void robot_wear(bool hood);          // 服装（普段の姿か、ハッカーの服）
void robot_mouth(const FaceMouth &m);          // 口パク: 音の口の形が分かっているとき（読み上げ）。顔を描く直前に毎回入れる
void robot_voice(float level);                 // 声の大きさ 0..1（黙っている間は 0）。robot_tick の前に毎回入れる。音の形が分からない声（Realtime）は、これだけで話しているように動かす
bool robot_lively();                           // 待機の動きで、口を速く動かしている
void robot_idle_play(int i);                   // 待機の i 番目の間をすぐ始める（コンソールの idle）
void robot_battery(float level, FaceCharge charge);   // 電池の残量 0..1 と充電の様子。頭の 4 段の目盛りと、それに重ねる印に出す
bool robot_acting();                // 頼まれた動きの途中か
// 遠隔操作で首を少し動かす（1 上 2 下 3 左 4 右）。首の持ち主が Remote のときだけ
void robot_head_nudge(int dir);
// 首を、スマホで最後に決めた向きに戻す（見張りを始めるとき）
void robot_head_home();
// 動きを dt 秒だけ進め、首に伝える。顔を出していなくても呼び続ける
void robot_tick(float dt);
// 今の動きを 3D の顔に伝える（dt は前の 1 枚からの秒数）。あとは face3d_band で描く
void robot_face_mouth(int *y0, int *y1);   // 前の 1 枚の、口だけを今の形に替える。描き直す行を返す
void robot_face_update(float dt);
