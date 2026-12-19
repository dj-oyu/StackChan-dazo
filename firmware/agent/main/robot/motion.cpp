#include "motion.h"
#include <math.h>
#include <string.h>

// ---------- 動きの定義 ----------
// sec 秒の間、動きの中心から (yaw, pitch) だけ離れたところを、emotion の顔で見る。
// neck は、そのうち首を使う割合（0 なら顔と目だけ、1 なら最後は首だけで向く）。shadow は暗くなるエモートの深さ（0..1）
// roll は画面の頭の傾き（度。右へ傾けるのが正）。gesture は、このキーの間の手のしぐさ（NONE なら動きの Clip のしぐさ）。mark は漫符（同じく）
// act は、声を出さずに口を動かす動き。表情の口に重ねるので、どの表情でも使える
enum MouthAct { ACT_NONE, ACT_TALK, ACT_LAUGH, ACT_SMILE, ACT_HUM, ACT_YAWN };
struct Key { float sec, yaw, pitch, neck; FaceEmotion emotion; float shadow = 0, roll = 0; FaceGesture gesture = GESTURE_NONE; FaceMark mark = MARK_NONE; MouthAct act = ACT_NONE; };   // 暗くなる・傾く動きは、最後のキーで戻す
static const Key kStill[] = {{1, 0, 0, 0, FACE_NEUTRAL}};
// 待機の動きの「間」。数秒ずつの間を乱数で選んでつなぐ（下の kBeats）。手はふだん引っ込めておき、ときどき出す（ユーザー: 手が出っぱなしなのは気になる）
static const Key kRest[] = {{5, 14, 2, 0.5f, FACE_NEUTRAL}};   // ぼんやり、少し横を見ている
static const Key kLook[] = {{3.5f, -26, 6, 0.5f, FACE_NEUTRAL}, {1.5f, -4, 4, 0.5f, FACE_NEUTRAL}, {3.5f, 24, 10, 0.5f, FACE_NEUTRAL}};   // 左右を見回す
static const Key kGlance[] = {{2, 16, -4, 0, FACE_NEUTRAL}, {1.5f, 0, 0, 0, FACE_NEUTRAL}};   // 顔と目だけで、ちらっと見る
static const Key kGaze[] = {{4, 18, 12, 0.5f, FACE_NEUTRAL}, {1.5f, 4, 4, 0.5f, FACE_NEUTRAL}};
static const Key kChin[] = {{7, -6, 8, 0.3f, FACE_DOUBT, 0, -6, GESTURE_CHIN}, {1, 0, 2, 0.3f, FACE_NEUTRAL}};   // 考えごと: あごに手、少し首をかしげる
static const Key kYawn[] = {{2.5f, 0, 10, 0.3f, FACE_SLEEPY, 0, 0, GESTURE_COVER_MOUTH, MARK_NONE, ACT_YAWN}, {1.5f, 0, 4, 0.5f, FACE_NEUTRAL}};   // あくび
static const Key kSmile[] = {{5, 0, 0, 0.5f, FACE_HAPPY, 0, 8, GESTURE_CHEEKS, MARK_SHY}, {1, 0, 2, 0.5f, FACE_NEUTRAL}};   // にこっと照れて、頬に手
static const Key kHum[] = {{1.2f, 5, 6, 0, FACE_HAPPY, 0, 4, GESTURE_NONE, MARK_NOTE, ACT_HUM}, {1.2f, -5, 6, 0, FACE_HAPPY, 0, -4, GESTURE_NONE, MARK_NOTE, ACT_HUM},
                           {1.2f, 5, 6, 0, FACE_HAPPY, 0, 4, GESTURE_NONE, MARK_NOTE, ACT_HUM}, {1, 0, 2, 0, FACE_NEUTRAL}};   // 鼻歌で揺れる
static const Key kDizzy[] = {{2.5f, 4, 4, 0.2f, FACE_DOUBT, 0, 10, GESTURE_NONE, MARK_DIZZY}, {1, 0, 2, 0.3f, FACE_NEUTRAL}};   // くらっとする
static const Key kHello[] = {{2.5f, 8, 8, 0.4f, FACE_HAPPY, 0, 6, GESTURE_WAVE}, {1, 0, 2, 0.4f, FACE_NEUTRAL}};   // こちらに手を振る
static const Key kStretch[] = {{1.8f, 0, 14, 0.4f, FACE_SLEEPY, 0, 0, GESTURE_BANZAI}, {1.2f, 0, 4, 0.4f, FACE_HAPPY, 0, 0, GESTURE_NONE, MARK_NONE, ACT_SMILE}};   // のび
#define MOUTH(act) GESTURE_NONE, MARK_NONE, act
static const Key kLaugh[] = {{0.35f, 0, 12, 0.3f, FACE_HAPPY, 0, 5, MOUTH(ACT_LAUGH)}, {0.35f, 0, 4, 0.3f, FACE_HAPPY, 0, 5, MOUTH(ACT_LAUGH)},
                             {0.35f, 0, 12, 0.3f, FACE_HAPPY, 0, -3, MOUTH(ACT_LAUGH)}, {0.45f, 0, 4, 0.3f, FACE_HAPPY, 0, -3, MOUTH(ACT_LAUGH)},
                             {1.2f, 4, 6, 0.3f, FACE_GRIN_R, 0, 4}, {1, 0, 2, 0.3f, FACE_NEUTRAL}};   // あははと笑う
static const Key kTears[] = {{2.2f, -6, -8, 0, FACE_SAD, 0, -6}, {1.1f, 0, 2, 0, FACE_HAPPY, 0, 3, MOUTH(ACT_SMILE)}, {1.4f, -4, -8, 0, FACE_SAD, 0, -4},
                             {1.3f, 0, 4, 0.2f, FACE_HAPPY, 0, 4, MOUTH(ACT_LAUGH)}, {1, 0, 2, 0.2f, FACE_NEUTRAL}};   // 悲しい顔の途中で、ふっと笑う
static const Key kChat[] = {{2.4f, 3, 8, 0.3f, FACE_NEUTRAL, 0, 4, MOUTH(ACT_TALK)}, {0.8f, 0, 6, 0.3f, FACE_NEUTRAL, 0, 8}, {2, -3, 8, 0.3f, FACE_HAPPY, 0, -4, MOUTH(ACT_TALK)},
                            {0.9f, 0, 6, 0.3f, FACE_HAPPY, 0, 0, MOUTH(ACT_SMILE)}, {1, 0, 2, 0.3f, FACE_NEUTRAL}};   // 画面の中から、声を出さずに話しかける
static const Key kCoax[] = {{1.2f, -20, 4, 0.4f, FACE_POUT_L, 0, -6}, {1.5f, -14, 4, 0.4f, FACE_POUT_L, 0, -4, MOUTH(ACT_TALK)}, {0.8f, -6, 2, 0.3f, FACE_POUT_L},
                            {1.3f, 0, 6, 0.3f, FACE_GRIN_L, 0, 5, MOUTH(ACT_LAUGH)}, {1, 0, 2, 0.3f, FACE_NEUTRAL}};   // すねてぶつぶつ言い、こらえきれずに笑う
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
static const Key kBeam[] = {{0.6f, 8, 8, 0.3f, FACE_GRIN_R, 0, 10, GESTURE_NONE, MARK_HEART}, {0.6f, -8, 8, 0.3f, FACE_GRIN_L, 0, -10, GESTURE_NONE, MARK_HEART}, {1.2f, 0, 6, 0.3f, FACE_HAPPY}};
static const Key kBounce[] = {{0.3f, 0, 14, 0.6f, FACE_HAPPY}, {0.3f, 0, 4, 0.3f, FACE_HAPPY}, {0.3f, 0, 14, 0.6f, FACE_HAPPY}, {0.3f, 0, 4, 0.3f, FACE_HAPPY}, {1, 0, 8, 0.4f, FACE_HAPPY}};
static const Key kSigh[] = {{1.2f, -10, -10, 0, FACE_SAD, 0, -8, GESTURE_NONE, MARK_SWEAT}, {1.5f, -14, -12, 0.2f, FACE_SAD, 0, -10, GESTURE_NONE, MARK_SWEAT}, {0.8f, 0, -4, 0, FACE_SAD}};
static const Key kPout[] = {{0.4f, 0, 4, 0, FACE_ANGRY}, {2, -35, 6, 0.6f, FACE_POUT_L, 0, -6}, {0.8f, -10, 2, 0.3f, FACE_POUT_L}};   // ぷいっとそっぽを向く
static const Key kGlare[] = {{0.5f, 0, 6, 0, FACE_ANGRY, 0.7f}, {1.8f, 0, 4, 0, FACE_ANGRY, 0.7f}, {0.8f, 0, 2, 0, FACE_ANGRY}};   // 暗い顔でじっとにらむ
static const Key kTilt[] = {{2.2f, 6, 6, 0.3f, FACE_DOUBT, 0, 14}, {0.8f, 0, 2, 0, FACE_NEUTRAL}};   // 小首をかしげる
static const Key kPonder[] = {{1.5f, -16, 14, 0.5f, FACE_DOUBT}, {1.2f, -10, 10, 0.4f, FACE_DOUBT, 0, -8}, {0.8f, 0, 2, 0.3f, FACE_NEUTRAL}};
static const Key kDoze[] = {{1.2f, 0, -8, 0, FACE_SLEEPY, 0, 6, GESTURE_NONE, MARK_SLEEP}, {1.2f, 0, -14, 0, FACE_SLEEPY, 0, 12, GESTURE_NONE, MARK_SLEEP}, {0.3f, 0, 8, 0.4f, FACE_NEUTRAL}, {1, 0, 0, 0, FACE_SLEEPY}};   // うとうとして、はっと起きる
static const Key kSmirk[] = {{0.6f, -6, 2, 0, FACE_SMIRK_L, 0, -6}, {1.6f, -10, 0, 0.3f, FACE_SMIRK_L, 0, -6}, {0.8f, 0, 2, 0, FACE_NEUTRAL}};

// 名前は、頼める動きだけにある。group は気持ちのグループで、エージェントはこの名前で頼む（ないものは、動きの名前で頼む）。
// gesture は、その動きの間の手のしぐさ（手を出せる大きさの画面だけ。motion_face）。NONE なら手を引っ込める
struct Clip { const char *name; const Key *keys; int n; const char *group = nullptr; FaceGesture gesture = GESTURE_NONE; FaceMark mark = MARK_NONE; };
#define CLIP(name, keys, ...) {name, keys, sizeof keys / sizeof *keys, __VA_ARGS__}
static const Clip kClips[] = {   // MotionClip の順
    CLIP(nullptr, kStill), CLIP(nullptr, kRest), CLIP(nullptr, kThink, nullptr, GESTURE_CHIN), CLIP(nullptr, kListen), CLIP(nullptr, kHear),
    CLIP(nullptr, kSpeak), CLIP(nullptr, kReply, nullptr, GESTURE_THUMBS_UP), CLIP(nullptr, kSorry, nullptr, GESTURE_COVER_MOUTH, MARK_SWEAT),
    CLIP("nod", kNod), CLIP("shake", kShake, nullptr, GESTURE_WAVE), CLIP("look_left", kLeft), CLIP("look_right", kRight), CLIP("look_up", kUp),
    CLIP("happy", kHappy, "happy", GESTURE_CHEEKS, MARK_HEART), CLIP("beam", kBeam, "happy", GESTURE_CHEEKS, MARK_HEART),
    CLIP("bounce", kBounce, "happy", GESTURE_BANZAI, MARK_NOTE),
    CLIP("sad", kSorry, "sad", GESTURE_COVER_EYES, MARK_SWEAT), CLIP("gloom", kGloom, "sad", GESTURE_COVER_EYES),
    CLIP("sigh", kSigh, "sad", GESTURE_CHIN, MARK_SWEAT),
    CLIP("angry", kAngry, "angry", GESTURE_FISTS, MARK_ANGER), CLIP("pout", kPout, "angry", GESTURE_NONE, MARK_ANGER),
    CLIP("glare", kGlare, "angry", GESTURE_FISTS, MARK_ANGER),
    CLIP("doubt", kDoubt, "doubt", GESTURE_CHIN), CLIP("tilt", kTilt, "doubt", GESTURE_CHEEKS), CLIP("ponder", kPonder, "doubt", GESTURE_CHIN),
    CLIP("sleepy", kSleepy, "sleepy", GESTURE_COVER_MOUTH, MARK_SLEEP), CLIP("doze", kDoze, "sleepy", GESTURE_NONE, MARK_SLEEP),
    CLIP("scheme", kScheme, "mischief", GESTURE_CHIN),
    CLIP("smirk", kSmirk, "mischief", GESTURE_COVER_MOUTH),
};
// 気持ちのグループに重ねる、頭の傾き（度）と頬の赤みの上限。頼まれるたびに、それぞれ半分の確率で、上限の半分から上限までを重ねる
struct Overlay { const char *group; float roll, blush; };
static const Overlay kOverlays[] = {{"happy", 8, 0.7f}, {"sad", 8, 0}, {"angry", 5, 0.5f}, {"doubt", 12, 0}, {"sleepy", 10, 0}, {"mischief", 8, 0.3f}};
static constexpr int kClipCount = sizeof kClips / sizeof *kClips;
// 待機の間と、選ばれやすさ。選ぶたびに、左右を乱数で入れ替え、角度を 0.7〜1.3 倍、長さを 0.75〜1.35 倍にする
struct Beat { const Key *keys; int n, weight; };
#define BEAT(keys, w) {keys, sizeof keys / sizeof *keys, w}
static const Beat kBeats[] = {
    BEAT(kRest, 4), BEAT(kLook, 3), BEAT(kGlance, 3), BEAT(kGaze, 2), BEAT(kHum, 2), BEAT(kTilt, 2), BEAT(kChin, 1), BEAT(kYawn, 1),
    BEAT(kSmile, 1), BEAT(kHello, 1), BEAT(kStretch, 1), BEAT(kPonder, 1), BEAT(kDoze, 1), BEAT(kSmirk, 1), BEAT(kSigh, 1), BEAT(kBeam, 1),
    BEAT(kDizzy, 1), BEAT(kLaugh, 2), BEAT(kChat, 2), BEAT(kTears, 1), BEAT(kCoax, 1),
};

static bool once(const Motion &m) { return m.clip >= MOTION_REPLY; }   // 1 回だけの動きか（ほかは、最後まで行ったら最初に戻る）
static float rnd(Motion &m);
// 待機の次の間を選ぶ。休み（0 番）のほかは、同じ間を続けない
static void next_beat(Motion &m) {
    int total = 0;
    for (const Beat &b : kBeats) total += b.weight;
    int pick;
    do {
        int w = (int)(rnd(m) * total) % total;
        for (pick = 0; w >= kBeats[pick].weight; pick++) w -= kBeats[pick].weight;
    } while (pick && pick == m.beat);
    m.beat = pick;
    m.beat_flip = rnd(m) < 0.5f ? -1 : 1;
    m.beat_size = 0.7f + 0.6f * rnd(m);
    m.beat_time = 0.75f + 0.6f * rnd(m);
}
static void start(Motion &m, int clip) {
    m.clip = clip;
    m.t = 0;
    if (clip == MOTION_IDLE) next_beat(m);
}
// 1 回だけの動きをしていないときの動き
static int base(const Motion &m) {
    static const int kStatus[] = {MOTION_STILL, MOTION_LISTEN, MOTION_HEAR, MOTION_THINK, MOTION_SPEAK};   // MotionStatus の順
    if (m.status != STATUS_NONE) return kStatus[m.status];
    return !m.idle ? MOTION_STILL : m.mood == MOOD_THINKING ? MOTION_THINK : MOTION_IDLE;
}

// ---------- 1 つの狙いを、目・頭・首に分ける ----------
static constexpr float kBlinkSec = 0.3f, kShadowSec = 0.25f;   // kShadowSec は暗くなる・明るくなる速さ（時定数）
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
    // SG90 の待機時は小さな視線を画面に任せ、見回すときだけ首を大きく使う。
    if (m.sg90 && m.clip == MOTION_IDLE && share > 0)
        share = fabsf(look * share) < 3.5f ? 0 : fminf(0.8f, 22 / fabsf(look));
    if (m.neck_on) a.goal = clampf(a.aim + look * share, lo, hi);
    if (m.neck_on && once(m)) follow(a, 6, 45, dt);
    else if (m.neck_on) follow(a, 3, 30, dt);   // 待機の動きはゆっくり。急に動かすと電流が増え、電源が落ちることがある
    else follow(a, 8, 60, dt);             // スマホからの操作には早めに応える
    // 首がまだ届いていない分は、顔が先に向いておく。顔の受け持ちは、それに足す
    float face = clampf(a.goal - a.neck + (m.face_on ? look * (1 - share) : 0), -kFaceMax, kFaceMax);
    a.head += (face - a.head) * (1 - expf(-dt * kHeadRate));
    a.eye += (face - a.eye) * (1 - expf(-dt * kEyeRate));
}

static float rnd(Motion &m) {
    m.rng = m.rng * 1664525u + 1013904223u;
    return (float)(m.rng >> 8) / 16777216.0f;
}

// ---------- 口 ----------
void motion_voice(Motion &m, float level) { m.voice = level; }
bool motion_lively(const Motion &m) { return m.act == ACT_TALK || m.act == ACT_LAUGH; }

// 声を出さないおしゃべりの「声の大きさ」。1 秒前後の句の間に短い間を置き、句の中ではゆっくり強弱をつける。拍と音は babble が決める
static float murmur(Motion &m, float dt) {
    if ((m.phrase -= dt) < -0.35f) m.phrase = 0.5f + 1.1f * rnd(m);   // 0 より下は、句の間
    return m.phrase > 0 ? 0.55f + 0.3f * sinf(m.act_t * 5) : 0;
}
// 口の動きごとの、2 つの形の行き来。t は始めてからの秒数
static FaceMouth act_mouth(int act, float t) {
    static constexpr FaceMouth kOpen = {0.85f, 0.2f, 0, 0, 0.45f, 0}, kHalf = {0.35f, 0.1f, 0, 0, 0.6f, 0};
    const auto wave = [](float x) { return 0.5f - 0.5f * cosf(6.2832f * x); };   // 0 から始まる 0..1 の波
    if (act == ACT_LAUGH) return mouth_mix(kHalf, kOpen, wave(t * 4.2f));        // あ・は・は
    if (act == ACT_HUM) return mouth_mix(kMouths[MOUTH_N], kMouths[MOUTH_U], wave(t * 1.4f));
    if (act == ACT_YAWN) return mouth_mix(kMouths[MOUTH_REST], {1, -0.1f, 0.35f, 0, 0, 0}, t < 2.4f ? sqrtf(wave(t / 2.4f)) : 0);
    return {0.5f, 0.2f, 0, 0, 0.5f, 0};   // ACT_SMILE: 口を開けてにこっと
}
// 声があれば、その大きさに合わせる。なければ、動きの定義（act）で動かす。どちらもなければ、表情の口に戻る
static void mouth(Motion &m, int act, float dt) {
    m.quiet = m.voice > 0.01f ? 0 : m.quiet + dt;
    if (!m.face_on || m.quiet < 1) act = ACT_NONE;
    m.act_t = act == m.act ? m.act_t + dt : 0, m.act = act;
    if (act <= ACT_TALK) m.mouth = lips_babble(m.babble, act ? murmur(m, dt) : m.voice, dt);
    else m.mouth = m.babble.now = mouth_mix(m.babble.now, act_mouth(act, m.act_t), 1 - expf(-dt / 0.04f));
}

// 今の動きのキー。待機なら今の間のキーで、左右・角度・長さの倍率も返す（ほかは 1）
static const Key *keys(const Motion &m, int &n, float &flip, float &size, float &time) {
    const bool idle = m.clip == MOTION_IDLE;
    const Beat &b = kBeats[m.beat];
    n = idle ? b.n : kClips[m.clip].n;
    flip = idle ? m.beat_flip : 1, size = idle ? m.beat_size : 1, time = idle ? m.beat_time : 1;
    return idle ? b.keys : kClips[m.clip].keys;
}
static float length(const Motion &m) {
    int n;
    float flip, size, time, total = 0;
    const Key *k = keys(m, n, flip, size, time);
    for (int i = 0; i < n; i++) total += k[i].sec * time;
    return total;
}
// 左右を入れ替えた表情（片側だけの表情は、反対側のものに）
static FaceEmotion mirror(FaceEmotion e) { return e >= FACE_SMIRK_L && e <= FACE_GRIN_R ? (FaceEmotion)(e ^ 1) : e; }

void motion_step(Motion &m, float dt) {
    m.t += dt;
    const float total = length(m);
    if (m.t >= total && once(m)) start(m, base(m));
    else if (m.t >= total && m.clip == MOTION_IDLE) m.t -= total, next_beat(m);
    else m.t = fmodf(m.t, total);
    const Clip &c = kClips[m.clip];
    int n;
    float flip, size, time;
    const Key *k = keys(m, n, flip, size, time), *last = k + n - 1;
    for (float end = k->sec * time; m.t >= end && k < last; end += k->sec * time) k++;
    axis(m, m.yaw, k->yaw * flip * size, k->neck, -kYawMax, kYawMax, dt);
    axis(m, m.pitch, k->pitch * size, k->neck, kPitchMin, kPitchMax, dt);
    m.emotion = !m.face_on ? FACE_NEUTRAL : flip < 0 ? mirror(k->emotion) : k->emotion;   // ほかの持ち主の感情の指定は、まだない
    m.gesture = !m.face_on ? GESTURE_NONE : k->gesture != GESTURE_NONE ? k->gesture : c.gesture;
    // 漫符は、待機ではその間のキーのものだけ。頼まれた動きでは、最後のキー（戻るところ）では出さない
    const bool tail = n > 1 && k == last && once(m);
    m.mark = !m.face_on ? MARK_NONE : k->mark != MARK_NONE ? k->mark : m.clip == MOTION_IDLE || tail ? MARK_NONE : c.mark;
    m.shadow += ((m.face_on ? k->shadow : 0) - m.shadow) * (1 - expf(-dt / kShadowSec));
    const bool over = m.face_on && motion_acting(m);   // 重ねたものは、頼まれた動きの間だけ
    m.roll += ((m.face_on ? k->roll * flip : 0) + (over ? m.add_roll : 0) - m.roll) * (1 - expf(-dt * kHeadRate));
    m.blush += ((over ? m.add_blush : 0) - m.blush) * (1 - expf(-dt / kShadowSec));
    mouth(m, k->act, dt);
    // まばたきの間は乱数で 2〜6 秒。ときどき続けて 2 回
    if ((m.blink_t += dt) >= m.blink_gap) m.blink_t = 0, m.blink_gap = rnd(m) < 0.15f ? 0.45f : 2 + 4 * rnd(m);
}

void motion_beat(Motion &m, int i) {
    if (m.clip != MOTION_IDLE || i < 0 || i >= (int)(sizeof kBeats / sizeof *kBeats)) return;
    next_beat(m);
    m.beat = i, m.t = 0;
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
    in.battery = m.battery, in.charge = m.charge;
    in.mouth = m.mouth;
    if (m.blink_t < kBlinkSec) in.blink = sinf(3.14159265f * m.blink_t / kBlinkSec);
    // 手は 480 行の画面（ESP-Mosaico）だけ。CoreS3 の 240 行では、手の多くが画面の下に切れる
    static constexpr bool kHands = kFaceH >= 480;
    if (kHands) in.gesture = m.gesture;
    in.mark = m.mark;
    return in;
}
