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
static const Key kThink[] = {      // 考えている間、右上と左上をゆっくり見る
    {3, 16, 12, 0.4f, FACE_DOUBT},
    {1.5f, 6, 4, 0.4f, FACE_NEUTRAL},
    {3, -14, 12, 0.4f, FACE_DOUBT},
    {1.5f, -4, 4, 0.4f, FACE_NEUTRAL},
};
// 首は下の端（kPitchMin）より下へ行けない。下を向くのは顔だけにし、うなずくときは首を上げてから戻す
static const Key kReply[] = {{0.5f, 0, 14, 0.6f, FACE_HAPPY}, {0.5f, 0, -8, 0, FACE_HAPPY}, {2, 0, 8, 0.5f, FACE_HAPPY}};
static const Key kSorry[] = {{0.8f, 0, -12, 0, FACE_SAD}, {0.7f, -12, -12, 0.3f, FACE_SAD}, {0.7f, 12, -12, 0.3f, FACE_SAD}, {1, 0, -12, 0, FACE_SAD}};
static const Key kNod[] = {{0.5f, 0, 14, 0.7f, FACE_NEUTRAL}, {0.5f, 0, -12, 0, FACE_NEUTRAL}, {0.5f, 0, 14, 0.7f, FACE_HAPPY}, {0.6f, 0, -12, 0, FACE_HAPPY}};
static const Key kShake[] = {{0.5f, -20, 0, 0.5f, FACE_NEUTRAL}, {0.6f, 20, 0, 0.5f, FACE_NEUTRAL}, {0.6f, -20, 0, 0.5f, FACE_NEUTRAL}, {0.5f, 12, 0, 0.5f, FACE_NEUTRAL}};
static const Key kLeft[] = {{2.5f, -40, 2, 0.6f, FACE_NEUTRAL}};
static const Key kRight[] = {{2.5f, 40, 2, 0.6f, FACE_NEUTRAL}};
static const Key kUp[] = {{2.5f, 0, 26, 0.6f, FACE_NEUTRAL}};
static const Key kHappy[] = {{0.5f, -12, 12, 0.5f, FACE_HAPPY}, {0.5f, 12, 12, 0.5f, FACE_HAPPY}, {0.5f, -12, 12, 0.5f, FACE_GRIN_L}, {1.5f, 0, 8, 0.5f, FACE_GRIN_L}};
static const Key kAngry[] = {{0.6f, -14, 0, 0.5f, FACE_ANGRY}, {0.6f, 14, 0, 0.5f, FACE_ANGRY}, {1.8f, 0, 4, 0.3f, FACE_ANGRY}};
static const Key kDoubt[] = {{3, 18, 10, 0.5f, FACE_DOUBT}};
static const Key kSleepy[] = {{1.5f, 0, -10, 0, FACE_SLEEPY}, {0.4f, 0, 8, 0.4f, FACE_SLEEPY}, {1.8f, 0, -12, 0, FACE_SLEEPY}};

struct Clip { const char *name; const Key *keys; int n; };   // 名前は、頼める動きだけにある
#define CLIP(name, keys) {name, keys, sizeof keys / sizeof *keys}
static const Clip kClips[] = {   // MotionClip の順
    CLIP(nullptr, kStill), CLIP(nullptr, kIdle), CLIP(nullptr, kThink), CLIP(nullptr, kReply), CLIP(nullptr, kSorry),
    CLIP("nod", kNod), CLIP("shake", kShake), CLIP("look_left", kLeft), CLIP("look_right", kRight), CLIP("look_up", kUp),
    CLIP("happy", kHappy), CLIP("sad", kSorry), CLIP("angry", kAngry), CLIP("doubt", kDoubt), CLIP("sleepy", kSleepy),
};
static constexpr int kClipCount = sizeof kClips / sizeof *kClips;

static bool once(const Motion &m) { return m.clip >= MOTION_REPLY; }   // 1 回だけの動きか（ほかは、最後まで行ったら最初に戻る）
static void start(Motion &m, int clip) {
    m.clip = clip;
    m.t = 0;
}
// 1 回だけの動きをしていないときの動き
static int base(const Motion &m) { return !m.idle ? MOTION_STILL : m.mood == MOOD_THINKING ? MOTION_THINK : MOTION_IDLE; }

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
    if (m.neck_on && once(m)) follow(a, 6, 45, dt);
    else if (m.neck_on) follow(a, 3, 30, dt);   // 待機の動きはゆっくり。急に動かすと電流が増え、電源が落ちることがある
    else follow(a, 8, 60, dt);             // スマホからの操作には早めに応える
    // 首がまだ届いていない分は、顔が先に向いておく。顔の受け持ちは、それに足す
    float face = clampf(a.goal - a.neck + (m.face_on ? look * (1 - share) : 0), -kFaceMax, kFaceMax);
    a.head += (face - a.head) * (1 - expf(-dt * kHeadRate));
    a.eye += (face - a.eye) * (1 - expf(-dt * kEyeRate));
}

// ---------- 口 ----------
// 読み上げの声の大きさで開く。速く開いてゆっくり閉じ、小さな声は閉じ、大きな声でも開ききらない。
// 同じ大きさの声が続いても固まらないよう、音節くらいの長さ（90〜210 ms）で開け閉めし、その長さと大きさを乱数で決める。
// 周期がないので、くり返しには見えない。話しはじめの 1 回は大きく開ける
static constexpr float kGate = 0.06f, kFull = 0.7f, kOpenMax = 0.85f, kAttack = 0.025f, kRelease = 0.09f;
void motion_voice(Motion &m, float level) { m.voice = level; }
static float rnd(Motion &m) {
    m.rng = m.rng * 1664525u + 1013904223u;
    return (float)(m.rng >> 8) / 16777216.0f;
}
static void syllable(Motion &m, float k) {
    m.syl_len = 0.09f + 0.12f * rnd(m);
    m.syl_k = k;
    m.syl_left += m.syl_len;
}
static void mouth(Motion &m, float dt) {
    float want = 0;
    if (m.voice > kGate) {
        if (m.mouth == 0) { m.syl_left = 0; syllable(m, 1); m.syl_left *= 0.6f; }   // 話しはじめは、開いていくところから
        if ((m.syl_left -= dt) <= 0) syllable(m, 0.45f + 0.55f * rnd(m));
        if (m.syl_left <= 0) m.syl_left = m.syl_len;   // dt が長すぎたとき
        const float open = sinf(3.14159265f * (1 - m.syl_left / m.syl_len));
        want = kOpenMax * fminf((m.voice - kGate) / (kFull - kGate), 1) * m.syl_k * (0.3f + 0.7f * open);
    }
    m.mouth += (want - m.mouth) * (1 - expf(-dt / (want > m.mouth ? kAttack : kRelease)));
    if (want == 0 && m.mouth < 0.02f) m.mouth = 0;   // 黙ったら閉じきる
}

void motion_step(Motion &m, float dt) {
    mouth(m, dt);
    float total = 0;
    for (int i = 0; i < kClips[m.clip].n; i++) total += kClips[m.clip].keys[i].sec;
    m.t += dt;
    if (m.t >= total && once(m)) start(m, base(m));
    else m.t = fmodf(m.t, total);
    const Clip &c = kClips[m.clip];
    const Key *k = c.keys;
    for (float end = k->sec; m.t >= end && k < c.keys + c.n - 1; end += k->sec) k++;
    axis(m, m.yaw, k->yaw, k->neck, -kYawMax, kYawMax, dt);
    axis(m, m.pitch, k->pitch, k->neck, kPitchMin, kPitchMax, dt);
    m.emotion = m.face_on ? k->emotion : FACE_NEUTRAL;   // ほかの持ち主の感情の指定は、まだない
    m.blink_t = fmodf(m.blink_t + dt, kBlinkEvery);
}

void motion_idle(Motion &m, bool on) {
    m.idle = on;
    if (!motion_acting(m)) start(m, base(m));
}

void motion_mood(Motion &m, MotionMood mood) {
    if (mood == m.mood) return;
    m.mood = mood;
    if (motion_acting(m)) return;
    if (m.idle && mood == MOOD_REPLYING) start(m, MOTION_REPLY);
    else if (m.idle && mood == MOOD_SORRY) start(m, MOTION_SORRY);
    else if (!once(m) && m.clip != base(m)) start(m, base(m));
}

void motion_play(Motion &m, int i) { start(m, MOTION_TOOLS + i); }
bool motion_acting(const Motion &m) { return m.clip >= MOTION_TOOLS; }
const char *motion_name(int i) { return MOTION_TOOLS + i < kClipCount ? kClips[MOTION_TOOLS + i].name : nullptr; }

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
    in.hood = m.hood;
    in.battery = 1;   // 残量はまだ読んでいない
    in.mouth = m.mouth;
    if (m.blink_t < kBlinkSec) in.blink = sinf(3.14159265f * m.blink_t / kBlinkSec);
    return in;
}
