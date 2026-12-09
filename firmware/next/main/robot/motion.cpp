#include "motion.h"
#include <math.h>
#include <string.h>

// ---------- 動きの定義 ----------
// sec 秒の間、動きの中心から (yaw, pitch) だけ離れたところを、emotion の顔で見る。
// neck は、そのうち首を使う割合（0 なら顔と目だけ、1 なら最後は首だけで向く）。shadow は暗くなるエモートの深さ（0..1）
// roll は画面の頭の傾き（度。右へ傾けるのが正）。gesture は、このキーの間の手のしぐさ（NONE なら動きの Clip のしぐさ）
struct Key { float sec, yaw, pitch, neck; FaceEmotion emotion; float shadow = 0, roll = 0; FaceGesture gesture = GESTURE_NONE; };   // 暗くなる・傾く動きは、最後のキーで戻す
static const Key kStill[] = {{1, 0, 0, 0, FACE_NEUTRAL}};
// 手はふだん引っ込めておき、ときどき出す（ユーザー: 手が出っぱなしなのは気になる）
static const Key kIdle[] = {
    {9, 0, 0, 0.5f, FACE_NEUTRAL},
    {4, -26, 6, 0.5f, FACE_NEUTRAL},
    {7, -6, 8, 0.3f, FACE_DOUBT, 0, -6, GESTURE_CHIN},   // 考えごと: あごに手を当てて、少し首をかしげる
    {2, 16, -4, 0, FACE_NEUTRAL},      // 顔と目だけで、ちらっと見る
    {7, 26, 12, 0.5f, FACE_NEUTRAL},
    {2.5f, 0, 10, 0.3f, FACE_SLEEPY, 0, 0, GESTURE_COVER_MOUTH},   // あくび
    {4, 0, 4, 0.5f, FACE_NEUTRAL},
    {5, 0, 0, 0.5f, FACE_HAPPY, 0, 8, GESTURE_CHEEKS},   // にこっと、頬に手
};
static const Key kThink[] = {      // 考えている間、右上と左上をゆっくり見る
    {3, 16, 12, 0.4f, FACE_DOUBT},
    {1.5f, 6, 4, 0.4f, FACE_NEUTRAL},
    {3, -14, 12, 0.4f, FACE_DOUBT},
    {1.5f, -4, 4, 0.4f, FACE_NEUTRAL},
};
// 声の会話の間（首は持たないので、顔と目だけ）。待つ間は相手を見上げてにこやかに、声が来たら小さくうなずき、喋る間はにこやかに揺れる
static const Key kListen[] = {{2.5f, 7, 8, 0, FACE_HAPPY}, {2.5f, -7, 8, 0, FACE_HAPPY}};
static const Key kHear[] = {{0.35f, 0, 12, 0, FACE_NEUTRAL}, {0.35f, 0, 2, 0, FACE_NEUTRAL}, {0.5f, 0, 10, 0, FACE_NEUTRAL}};
static const Key kSpeak[] = {{1.2f, 5, 6, 0, FACE_HAPPY}, {1.2f, -5, 6, 0, FACE_HAPPY}};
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
static const Key kGloom[] = {{1, 0, -12, 0, FACE_SAD, 0.8f}, {1.5f, -6, -12, 0, FACE_SAD, 0.8f}, {1, 0, -6, 0, FACE_SAD}};
static const Key kScheme[] = {{0.8f, 0, -6, 0, FACE_SMIRK_R, 0.9f}, {1.6f, 10, -8, 0.3f, FACE_SMIRK_R, 0.9f}, {1, 0, 4, 0.3f, FACE_GRIN_R}};
static const Key kBeam[] = {{0.6f, 8, 8, 0.3f, FACE_GRIN_R, 0, 10}, {0.6f, -8, 8, 0.3f, FACE_GRIN_L, 0, -10}, {1.2f, 0, 6, 0.3f, FACE_HAPPY}};
static const Key kBounce[] = {{0.3f, 0, 14, 0.6f, FACE_HAPPY}, {0.3f, 0, 4, 0.3f, FACE_HAPPY}, {0.3f, 0, 14, 0.6f, FACE_HAPPY}, {0.3f, 0, 4, 0.3f, FACE_HAPPY}, {1, 0, 8, 0.4f, FACE_HAPPY}};
static const Key kSigh[] = {{1.2f, -10, -10, 0, FACE_SAD, 0, -8}, {1.5f, -14, -12, 0.2f, FACE_SAD, 0, -10}, {0.8f, 0, -4, 0, FACE_SAD}};
static const Key kPout[] = {{0.4f, 0, 4, 0, FACE_ANGRY}, {2, -35, 6, 0.6f, FACE_POUT_L, 0, -6}, {0.8f, -10, 2, 0.3f, FACE_POUT_L}};   // ぷいっとそっぽを向く
static const Key kGlare[] = {{0.5f, 0, 6, 0, FACE_ANGRY, 0.7f}, {1.8f, 0, 4, 0, FACE_ANGRY, 0.7f}, {0.8f, 0, 2, 0, FACE_ANGRY}};   // 暗い顔でじっとにらむ
static const Key kTilt[] = {{2.2f, 6, 6, 0.3f, FACE_DOUBT, 0, 14}, {0.8f, 0, 2, 0, FACE_NEUTRAL}};   // 小首をかしげる
static const Key kPonder[] = {{1.5f, -16, 14, 0.5f, FACE_DOUBT}, {1.2f, -10, 10, 0.4f, FACE_DOUBT, 0, -8}, {0.8f, 0, 2, 0.3f, FACE_NEUTRAL}};
static const Key kDoze[] = {{1.2f, 0, -8, 0, FACE_SLEEPY, 0, 6}, {1.2f, 0, -14, 0, FACE_SLEEPY, 0, 12}, {0.3f, 0, 8, 0.4f, FACE_NEUTRAL}, {1, 0, 0, 0, FACE_SLEEPY}};   // うとうとして、はっと起きる
static const Key kSmirk[] = {{0.6f, -6, 2, 0, FACE_SMIRK_L, 0, -6}, {1.6f, -10, 0, 0.3f, FACE_SMIRK_L, 0, -6}, {0.8f, 0, 2, 0, FACE_NEUTRAL}};

// 名前は、頼める動きだけにある。group は気持ちのグループで、エージェントはこの名前で頼む（ないものは、動きの名前で頼む）。
// gesture は、その動きの間の手のしぐさ（手を出せる大きさの画面だけ。motion_face）。NONE なら手を引っ込める
struct Clip { const char *name; const Key *keys; int n; const char *group = nullptr; FaceGesture gesture = GESTURE_NONE; };
#define CLIP(name, keys, ...) {name, keys, sizeof keys / sizeof *keys, __VA_ARGS__}
static const Clip kClips[] = {   // MotionClip の順
    CLIP(nullptr, kStill), CLIP(nullptr, kIdle), CLIP(nullptr, kThink, nullptr, GESTURE_CHIN), CLIP(nullptr, kListen), CLIP(nullptr, kHear),
    CLIP(nullptr, kSpeak), CLIP(nullptr, kReply, nullptr, GESTURE_THUMBS_UP), CLIP(nullptr, kSorry, nullptr, GESTURE_COVER_MOUTH),
    CLIP("nod", kNod), CLIP("shake", kShake, nullptr, GESTURE_WAVE), CLIP("look_left", kLeft), CLIP("look_right", kRight), CLIP("look_up", kUp),
    CLIP("happy", kHappy, "happy", GESTURE_CHEEKS), CLIP("beam", kBeam, "happy", GESTURE_CHEEKS), CLIP("bounce", kBounce, "happy", GESTURE_BANZAI),
    CLIP("sad", kSorry, "sad", GESTURE_COVER_EYES), CLIP("gloom", kGloom, "sad", GESTURE_COVER_EYES), CLIP("sigh", kSigh, "sad", GESTURE_CHIN),
    CLIP("angry", kAngry, "angry", GESTURE_FISTS), CLIP("pout", kPout, "angry"), CLIP("glare", kGlare, "angry", GESTURE_FISTS),
    CLIP("doubt", kDoubt, "doubt", GESTURE_CHIN), CLIP("tilt", kTilt, "doubt", GESTURE_CHEEKS), CLIP("ponder", kPonder, "doubt", GESTURE_CHIN),
    CLIP("sleepy", kSleepy, "sleepy", GESTURE_COVER_MOUTH), CLIP("doze", kDoze, "sleepy"), CLIP("scheme", kScheme, "mischief", GESTURE_CHIN),
    CLIP("smirk", kSmirk, "mischief", GESTURE_COVER_MOUTH),
};
// 気持ちのグループに重ねる、頭の傾き（度）と頬の赤みの上限。頼まれるたびに、それぞれ半分の確率で、上限の半分から上限までを重ねる
struct Overlay { const char *group; float roll, blush; };
static const Overlay kOverlays[] = {{"happy", 8, 0.7f}, {"sad", 8, 0}, {"angry", 5, 0.5f}, {"doubt", 12, 0}, {"sleepy", 10, 0}, {"mischief", 8, 0.3f}};
static constexpr int kClipCount = sizeof kClips / sizeof *kClips;

static bool once(const Motion &m) { return m.clip >= MOTION_REPLY; }   // 1 回だけの動きか（ほかは、最後まで行ったら最初に戻る）
static void start(Motion &m, int clip) {
    m.clip = clip;
    m.t = 0;
}
// 1 回だけの動きをしていないときの動き
static int base(const Motion &m) {
    static const int kStatus[] = {MOTION_STILL, MOTION_LISTEN, MOTION_HEAR, MOTION_THINK, MOTION_SPEAK};   // MotionStatus の順
    if (m.status != STATUS_NONE) return kStatus[m.status];
    return !m.idle ? MOTION_STILL : m.mood == MOOD_THINKING ? MOTION_THINK : MOTION_IDLE;
}

// ---------- 1 つの狙いを、目・頭・首に分ける ----------
static constexpr float kBlinkEvery = 4, kBlinkSec = 0.3f, kShadowSec = 0.25f;   // kShadowSec は暗くなる・明るくなる速さ（時定数）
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
    m.gesture = !m.face_on ? GESTURE_NONE : k->gesture != GESTURE_NONE ? k->gesture : c.gesture;
    m.shadow += ((m.face_on ? k->shadow : 0) - m.shadow) * (1 - expf(-dt / kShadowSec));
    const bool over = m.face_on && motion_acting(m);   // 重ねたものは、頼まれた動きの間だけ
    m.roll += ((m.face_on ? k->roll : 0) + (over ? m.add_roll : 0) - m.roll) * (1 - expf(-dt * kHeadRate));
    m.blush += ((over ? m.add_blush : 0) - m.blush) * (1 - expf(-dt / kShadowSec));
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

void motion_status(Motion &m, MotionStatus status) {
    if (status == m.status) return;
    m.status = status;
    if (!motion_acting(m)) start(m, base(m));
}

static const char *group(int c) { return kClips[c].group ? kClips[c].group : kClips[c].name; }
// グループの動きから乱数で 1 つ選ぶ。今やっている動きは、ほかにあれば選ばない
void motion_play(Motion &m, int i) {
    const char *g = motion_name(i);
    int pick[kClipCount], n = 0;
    for (int c = MOTION_TOOLS; g && c < kClipCount; c++)
        if (!strcmp(group(c), g) && c != m.clip) pick[n++] = c;
    if (n) start(m, pick[(int)(rnd(m) * n) % n]);
    else if (g) start(m, m.clip);   // 動きが 1 つだけのグループを、その途中でまた頼まれた
    m.add_roll = m.add_blush = 0;
    for (const Overlay &o : kOverlays) {
        if (!g || strcmp(o.group, g)) continue;
        if (rnd(m) < 0.5f) m.add_roll = o.roll * (0.5f + 0.5f * rnd(m)) * (rnd(m) < 0.5f ? -1 : 1);
        if (o.blush > 0 && rnd(m) < 0.5f) m.add_blush = o.blush * (0.5f + 0.5f * rnd(m));
    }
}
bool motion_acting(const Motion &m) { return m.clip >= MOTION_TOOLS; }
const char *motion_name(int i) {   // グループの名前を、表に初めて出てくる順に
    for (int c = MOTION_TOOLS; c < kClipCount; c++) {
        int d = MOTION_TOOLS;
        while (strcmp(group(d), group(c))) d++;
        if (d == c && i-- == 0) return group(c);
    }
    return nullptr;
}
const char *motion_clip_name(const Motion &m) { return kClips[m.clip].name; }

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
    in.shadow = m.shadow;
    in.roll = m.roll * kRad;
    in.blush = m.blush;
    in.battery = 1;   // 残量はまだ読んでいない
    in.mouth = m.mouth;
    if (m.blink_t < kBlinkSec) in.blink = sinf(3.14159265f * m.blink_t / kBlinkSec);
    // 手は 480 行の画面（ESP-Mosaico）だけ。CoreS3 の 240 行では、手の多くが画面の下に切れる
    static constexpr bool kHands = kFaceH >= 480;
    if (kHands) in.gesture = m.gesture;
    return in;
}
