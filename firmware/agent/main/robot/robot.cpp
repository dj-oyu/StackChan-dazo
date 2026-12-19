#include "robot/robot.h"
#include <math.h>
#include <string.h>
#include "devices/devices.h"
#include "esp_log.h"
#include "esp_random.h"
#include "jsample.h"

static const char *TAG = "dev";
static const char *PART[] = {"head", "face"};
static const char *DRIVER[] = {"NoOwner", "Remote", "Tool", "Status", "Tracker", "IdleAnim", "Beat"};
static RobotDriver s_head = DRIVER_NONE;
static Motion s_motion;   // 顔と首の動き。ここから両方に伝える

void robot_tracker(bool on) { ESP_LOGI(TAG, "tracker=%d", on); }
void robot_idle_motion(bool on) {
    ESP_LOGI(TAG, "idleMotion=%d", on);
#if CONFIG_SC_MOSAICO_SG90
    s_motion.sg90 = true;
#endif
    motion_idle(s_motion, on);
}
void robot_beat(bool on) { ESP_LOGI(TAG, "beat=%d", on); }
void robot_give(RobotPart part, RobotDriver driver) {
    ESP_LOGI(TAG, "%s=%s", PART[part], DRIVER[driver]);
    if (part == ROBOT_HEAD) {
        s_head = driver;
        s_motion.neck_on = driver == DRIVER_IDLE_ANIM || driver == DRIVER_TOOL;
        motion_stop(s_motion);   // 持ち主が替わったら、前の動きを続けない
    }
    if (part != ROBOT_FACE) return;
    s_motion.face_on = driver == DRIVER_IDLE_ANIM || driver == DRIVER_TOOL || driver == DRIVER_STATUS;
    if (driver != DRIVER_STATUS) motion_status(s_motion, STATUS_NONE);   // 会話の段は、顔をモードの表示が持つ間だけ
}
void robot_status(MotionStatus status) { motion_status(s_motion, status); }
void robot_mood(MotionMood mood) {
    static const char *MOOD[] = {"Calm", "Thinking", "Replying", "Sorry"};
    ESP_LOGI(TAG, "mood=%s", MOOD[mood]);
    motion_mood(s_motion, mood);
}
void robot_play(int i) {
    s_motion.rng ^= esp_random();   // 起動のたびに同じ順で選ばないように
    motion_play(s_motion, i);
    ESP_LOGI(TAG, "play: %s → %s", motion_name(i), motion_clip_name(s_motion));
}
void robot_wear(bool hood) {
    ESP_LOGI(TAG, "outfit=%s", hood ? "Hacker" : "Bare");
    s_motion.hood = hood;
}
void robot_mouth(const FaceMouth &m) { s_motion.mouth = s_motion.babble.now = m; }   // 声が途切れたら、今の口から babble が閉じる
void robot_voice(float level) { motion_voice(s_motion, level); }
bool robot_lively() { return motion_lively(s_motion); }
void robot_idle_play(int i) { motion_beat(s_motion, i); }
void robot_battery(float level, FaceCharge charge) { s_motion.battery = level, s_motion.charge = charge; }
bool robot_acting() { return motion_acting(s_motion); }

void robot_head_nudge(int dir) {
    if (s_head != DRIVER_REMOTE) return;   // 首を持っているのが遠隔操作のときだけ動かす
    static constexpr float kStep = 10;
    float yaw = s_motion.yaw.aim, pitch = s_motion.pitch.aim;
    if (dir == 1) pitch += kStep;
    if (dir == 2) pitch -= kStep;
    if (dir == 3) yaw -= kStep;
    if (dir == 4) yaw += kStep;
    motion_aim(s_motion, yaw, pitch);
}
void robot_head_home() { motion_aim(s_motion, s_motion.yaw.aim, s_motion.pitch.aim); }

// 角度を raw にして送る（元のファームと同じ: 0.3125 度で 1）。変わったときだけ送る
static void put(int id, float deg, int *last, int ms) {
    static int zero[3];
    if (!zero[id]) zero[id] = devices_servo_zero(id);   // NVS を読むのは 1 回だけ
    int raw = zero[id] + (int)lroundf(deg * 3.2f);
    if (raw == *last) return;
    *last = raw;
    devices_servo(id, raw, ms);
}

void robot_tick(float dt) {
    static float since_boot, since_put;
    static int last[2];
    bool starting = since_boot < 1.5f;   // 起動したときの向きは分からないので、最初の向きまでゆっくり動かして待つ
    static float since_seed = 1e9f;
    if ((since_seed += dt) > 30) since_seed = 0, s_motion.rng = esp_random(), s_motion.babble.rng = esp_random();   // 待機の動きの乱数列は、30 秒ごとにハードの乱数を種にし直す
    if (starting) since_boot += dt;
    else motion_step(s_motion, dt);
    since_put += dt;
    if (since_put < 0.04f) return;
    since_put = 0;
    // 顔を描く間は送れない（1 枚 約 42 ms）ので、100 ms かけて動かし、次に送るまでの間もサーボが動き続けるようにする
    put(1, motion_servo_yaw(s_motion), &last[0], starting ? 1000 : 100);
    put(2, s_motion.pitch.neck, &last[1], starting ? 1000 : 100);
}

// 試験用: 考え中の背景（文字の雨）を出し続ける（コンソールの rain）。1 は地の文、2 はコード入りの返事を流す
int g_rain_test = 0;
static void rain_test_feed(float dt) {
    static const char kText[] =   // 返事の受け皿と同じく、JSON の文字列の中身の形（改行は \\n）
        "明日の東京の天気を調べています。晴れ時々くもり、最高気温は18度の見込みです。\\n"
        "```python\\ndef forecast(city, day):\\n    data = api.get_weather(city)\\n    return data.temp[day]\\n\\n"
        "print(forecast(\\\"tokyo\\\", 1))\\n```\\n傘はいらなさそうですね。ほかに知りたいことはありますか？";
    static jsample_state st;
    static int at;
    static float t;
    jsg_t g[48];
    if ((t += dt) < 0.25f) return;
    t = 0;
    const int span = g_rain_test == 1 ? (int)(strstr(kText, "```") - kText) : (int)sizeof kText - 1;
    if (at >= span) at = 0, st = {};
    const int n = jsample(&st, kText + at, at + 64 < span ? 64 : span - at, 6, g, 48);
    at += 64;
    face3d_think_feed(g, n);
}
void robot_face_mouth(int *y0, int *y1) { face3d_mouth(s_motion.mouth, y0, y1); }
void robot_face_update(float dt) {
    FaceInput in = motion_face(s_motion);
    if (g_rain_test) in.think = 1, rain_test_feed(dt);
    face3d_update(in, dt);
}
