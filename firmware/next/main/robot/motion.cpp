#include "motion.h"
#include <math.h>

// ---------- 動きの定義 ----------
// sec 秒の間、動きの中心から (yaw, pitch) だけ離れたところを、emotion の顔で見る。
// neck は、そのうち首を使う割合（0 なら顔と目だけ、1 なら最後は首だけで向く）
struct Key { float sec, yaw, pitch, neck; FaceEmotion emotion; };
static const Key kStill[] = {{1, 0, 0, 0, FACE_NEUTRAL}};
static const Key kIdle[] = {
    {9, 0, 0, 0.5f, FACE_NEUTRAL},
    {4, -26, 6, 0.5f, FACE_NEUTRAL},
    {8, 0, 0, 0.5f, FACE_NEUTRAL},
    {2, 16, -4, 0, FACE_NEUTRAL},      // 顔と目だけで、ちらっと見る
    {7, 26, 12, 0.5f, FACE_NEUTRAL},
    {4, 0, 4, 0.5f, FACE_NEUTRAL},
    {6, 0, 0, 0.5f, FACE_HAPPY},
};
struct Clip { const Key *keys; int n; };   // 最後まで行ったら、最初に戻る
static const Clip kClips[] = {{kStill, 1}, {kIdle, sizeof kIdle / sizeof *kIdle}};   // MotionClip の順

// ---------- 1 つの狙いを、目・頭・首に分ける ----------
static constexpr float kBlinkEvery = 4, kBlinkSec = 0.3f;
static constexpr float kHeadRate = 5, kEyeRate = 12;   // 目、頭の順に追いかける（1 秒あたり）

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

// 速さの上限つきで、なめらかに追いかける（臨界減衰。dt が大きくても行きすぎない）
static void follow(MotionAxis &a, float rate, float max_speed, float dt) {
    float lim = 2 * max_speed / rate, e = clampf(a.neck - a.goal, -lim, lim);
    float k = expf(-rate * dt), v = (a.vel + rate * e) * dt;
    a.neck += (e + v) * k - e;
    a.vel = (a.vel - rate * v) * k;
}

static void axis(const Motion &m, MotionAxis &a, float look, float share, float lo, float hi, float dt) {
    if (m.neck_on) a.goal = clampf(a.aim + look * share, lo, hi);
    if (m.neck_on) follow(a, 3, 30, dt);   // 待機の動きはゆっくり。急に動かすと電流が増え、電源が落ちることがある
    else follow(a, 8, 60, dt);             // スマホからの操作には早めに応える
    // 首がまだ届いていない分は、顔が先に向いておく。顔の受け持ちは、それに足す
    float face = clampf(a.goal - a.neck + (m.face_on ? look * (1 - share) : 0), -kFaceMax, kFaceMax);
    a.head += (face - a.head) * (1 - expf(-dt * kHeadRate));
    a.eye += (face - a.eye) * (1 - expf(-dt * kEyeRate));
}

void motion_step(Motion &m, float dt) {
    const Clip &c = kClips[m.clip];
    float total = 0;
    for (int i = 0; i < c.n; i++) total += c.keys[i].sec;
    m.t = fmodf(m.t + dt, total);
    const Key *k = c.keys;
    for (float end = k->sec; m.t >= end && k < c.keys + c.n - 1; end += k->sec) k++;
    axis(m, m.yaw, k->yaw, k->neck, -kYawMax, kYawMax, dt);
    axis(m, m.pitch, k->pitch, k->neck, kPitchMin, kPitchMax, dt);
    m.emotion = m.face_on ? k->emotion : FACE_NEUTRAL;   // ほかの持ち主の感情の指定は、まだない
    m.blink_t = fmodf(m.blink_t + dt, kBlinkEvery);
}

void motion_aim(Motion &m, float yaw, float pitch) {
    m.yaw.aim = m.yaw.goal = clampf(yaw, -kYawMax, kYawMax);
    m.pitch.aim = m.pitch.goal = clampf(pitch, kPitchMin, kPitchMax);
}

void motion_stop(Motion &m) {
    m.yaw.goal = m.yaw.neck + m.yaw.vel / 8;   // 今の速さから止まれるところ
    m.pitch.goal = m.pitch.neck + m.pitch.vel / 8;
}

FaceInput motion_face(const Motion &m) {
    static constexpr float kRad = 3.14159265f / 180, kGaze = 2 * kRad;   // 目は約 29 度で端まで動く
    FaceInput in = {};
    in.emotion = m.emotion;
    in.yaw = m.yaw.head * kRad;
    in.pitch = -m.pitch.head * kRad;   // 顔は下が正
    in.gaze_x = m.yaw.eye * kGaze;
    in.gaze_y = -m.pitch.eye * kGaze;
    in.battery = 1;   // 残量はまだ読んでいない
    if (m.blink_t < kBlinkSec) in.blink = sinf(3.14159265f * m.blink_t / kBlinkSec);
    return in;
}
