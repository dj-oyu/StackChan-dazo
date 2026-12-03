// 動き（next/main/robot/motion.cpp）のテスト。顔と首が、1 つの定義からゆるく連動することを確かめる
#include "motion.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int s_bad;
#define CHECK(c) do { if (!(c)) { printf("motion_test.cpp:%d: %s\n", __LINE__, #c); s_bad++; } } while (0)

static void run(Motion &m, float sec, float dt = 0.02f) {
    for (float t = 0; t < sec - dt / 2; t += dt) motion_step(m, dt);
}
static float deg(float rad) { return rad * 57.29578f; }

static int find(const char *name) {
    for (int i = 0; motion_name(i); i++)
        if (strcmp(motion_name(i), name) == 0) return i;
    return -1;
}
// 名前の動きで、首と頭を合わせて一番大きく向いた左右の角度
static float turn(const char *name) {
    Motion m = {};
    m.neck_on = m.face_on = true;
    motion_play(m, find(name));
    float best = 0;
    while (motion_acting(m)) {
        motion_step(m, 0.02f);
        float y = m.yaw.neck + m.yaw.head;
        if (fabsf(y) > fabsf(best)) best = y;
    }
    return best;
}

int main() {
    // スマホで首を動かす: 目、頭、首の順に動きだし、最後は首だけが向く
    {
        Motion m = {};
        run(m, 3);
        motion_aim(m, 30, 20);
        run(m, 0.2f);
        FaceInput f = motion_face(m);
        CHECK(f.gaze_x > 0.3f);
        CHECK(deg(f.yaw) > m.yaw.neck && m.yaw.neck > 0);
        CHECK(f.pitch < 0);   // 顔は下が正、首は上が正
        CHECK(f.yaw > 0 && motion_servo_yaw(m) < 0);   // 顔は向かい合って見た右、サーボは自分の右が正。同じ側を向くなら符号は逆
        run(m, 5);
        f = motion_face(m);
        CHECK(fabsf(m.yaw.neck - 30) < 0.5f && fabsf(m.pitch.neck - 20) < 0.5f);
        CHECK(fabsf(deg(f.yaw)) < 0.5f && fabsf(f.gaze_x) < 0.05f);
    }
    // 待機の動き: 首と頭を足すと狙った向きになり、首も頭も少しずつ動く。首はゆっくり
    {
        Motion m = {};
        m.clip = MOTION_IDLE;
        m.neck_on = m.face_on = true;
        float lo = 0, hi = 0, face = 0, fast = 0, prev = 0;
        for (int i = 0; i < 4000; i++) {
            motion_step(m, 0.02f);
            float y = m.yaw.neck;
            lo = fminf(lo, y);
            hi = fmaxf(hi, y);
            face = fmaxf(face, fabsf(deg(motion_face(m).yaw)));
            fast = fmaxf(fast, fabsf(y - prev) / 0.02f);
            prev = y;
            CHECK(m.pitch.neck >= kPitchMin - 0.01f && m.pitch.neck <= kPitchMax);
        }
        CHECK(lo < -8 && hi > 8 && lo > -20 && hi < 20);
        CHECK(face > 8 && face <= kFaceMax + 0.01f);
        CHECK(fast < 45);
    }
    // 首の持ち主がほかにいれば、首は動かさず顔だけが動く。顔の持ち主がほかにいれば、その逆
    {
        Motion m = {};
        run(m, 3);
        float y0 = m.yaw.neck, p0 = m.pitch.neck, face = 0;
        m.clip = MOTION_IDLE;
        m.face_on = true;
        for (int i = 0; i < 2000; i++) {
            motion_step(m, 0.02f);
            CHECK(fabsf(m.yaw.neck - y0) < 0.01f && fabsf(m.pitch.neck - p0) < 0.01f);
            face = fmaxf(face, fabsf(motion_face(m).yaw));
        }
        CHECK(face > 0.1f);
        Motion n = {};
        n.clip = MOTION_IDLE;
        n.neck_on = true;
        for (int i = 0; i < 2000; i++) { motion_step(n, 0.02f); CHECK(motion_face(n).emotion == FACE_NEUTRAL); }
    }
    // 途中で止めたら（文字入力など）、すぐ減速して止まる。見張りの前は、スマホで決めた向きに戻る
    {
        Motion m = {};
        motion_aim(m, 40, 20);
        run(m, 5);
        m.clip = MOTION_IDLE;
        m.neck_on = m.face_on = true;
        run(m, 10);
        for (int i = 0; i < 2000 && fabsf(m.yaw.vel) < 5; i++) motion_step(m, 0.02f);
        CHECK(fabsf(m.yaw.vel) >= 5);
        m.neck_on = false;
        motion_stop(m);
        float y0 = m.yaw.neck;
        run(m, 1);
        CHECK(fabsf(m.yaw.neck - y0) < 3 && fabsf(m.yaw.vel) < 0.1f);
        motion_aim(m, m.yaw.aim, m.pitch.aim);
        run(m, 3);
        CHECK(fabsf(m.yaw.neck - 40) < 0.5f && fabsf(m.pitch.neck - 20) < 0.5f);
    }
    // 可動範囲。実機の首は約 12 度で止まるので、起動した直後でも、それより下へは押さない
    {
        Motion m = {};
        CHECK(m.pitch.neck >= 13 && m.pitch.goal >= 13 && m.pitch.aim >= 13);
        motion_aim(m, 500, -50);
        run(m, 10);
        CHECK(fabsf(m.yaw.neck - kYawMax) < 0.5f && fabsf(m.pitch.neck - kPitchMin) < 0.5f);
        motion_aim(m, -500, 500);
        run(m, 15);
        CHECK(fabsf(m.yaw.neck + kYawMax) < 0.5f && fabsf(m.pitch.neck - kPitchMax) < 0.5f);
        CHECK(kPitchMin >= 13);
    }
    // 1 枚描くのが遅くても（QEMU は約 350 ms）、行きすぎず、同じところに落ち着く
    {
        Motion m = {};
        motion_aim(m, 60, 20);
        for (int i = 0; i < 40; i++) { motion_step(m, 0.35f); CHECK(m.yaw.neck < 61); }
        CHECK(fabsf(m.yaw.neck - 60) < 0.5f);
    }
    // 頼まれた動き（robot_motion）: 名前はどれも違う。首の範囲と速さを守り、1 回で終わって元に戻り、見て分かる
    for (int i = 0; motion_name(i); i++) {
        for (int j = 0; j < i; j++) CHECK(strcmp(motion_name(i), motion_name(j)) != 0);
        Motion m = {};
        m.neck_on = m.face_on = true;
        motion_play(m, i);
        CHECK(motion_acting(m));
        float fast = 0, seen = 0, sec = 0;
        for (; motion_acting(m) && sec < 10; sec += 0.02f) {
            float y = m.yaw.neck, p = m.pitch.neck;
            motion_step(m, 0.02f);
            fast = fmaxf(fast, fmaxf(fabsf(m.yaw.neck - y), fabsf(m.pitch.neck - p)) / 0.02f);
            seen = fmaxf(seen, fabsf(m.yaw.neck + m.yaw.head) + fabsf(m.pitch.neck - kPitchMin + m.pitch.head));
            if (m.emotion != FACE_NEUTRAL) seen = 90;
            CHECK(m.pitch.neck >= kPitchMin - 0.01f && m.pitch.neck <= kPitchMax + 0.01f);
        }
        CHECK(sec > 1 && sec < 6 && fast < 60 && seen > 8);
        run(m, 3);
        CHECK(m.clip == MOTION_STILL && fabsf(m.yaw.neck) < 0.5f && fabsf(m.pitch.neck - kPitchMin) < 0.5f);
    }
    // 左右は向かい合って見た側。うなずくときも、首は下の端より下へは行かず、上げて戻す
    {
        float left = turn("look_left"), right = turn("look_right");
        CHECK(left < -15 && right > 15);
        Motion m = {};
        m.neck_on = true;
        motion_play(m, find("nod"));
        float top = 0;
        while (motion_acting(m)) { motion_step(m, 0.02f); top = fmaxf(top, m.pitch.neck); }
        CHECK(top > kPitchMin + 3);
        CHECK(find("backflip") < 0);
    }
    // エージェントの様子: 考えている間は首をかしげ続け、返事ができたら 1 回だけ喜ぶ。すぐ次の様子になっても、途中で切らない
    {
        Motion m = {};
        m.neck_on = m.face_on = true;
        motion_idle(m, true);
        CHECK(m.clip == MOTION_IDLE);
        motion_mood(m, MOOD_THINKING);
        run(m, 30);
        CHECK(m.clip == MOTION_THINK && !motion_acting(m));
        motion_mood(m, MOOD_REPLYING);
        motion_mood(m, MOOD_CALM);
        run(m, 0.5f);
        CHECK(m.clip == MOTION_REPLY && m.emotion == FACE_HAPPY);
        run(m, 5);
        CHECK(m.clip == MOTION_IDLE);
        motion_mood(m, MOOD_THINKING);
        motion_mood(m, MOOD_SORRY);
        run(m, 0.5f);
        CHECK(m.emotion == FACE_SAD);
        motion_mood(m, MOOD_THINKING);   // 続けて次のターンが始まっても、しょんぼりしてから考える
        CHECK(m.clip == MOTION_SORRY);
        run(m, 5);
        CHECK(m.clip == MOTION_THINK);
        motion_mood(m, MOOD_REPLYING);
        motion_idle(m, false);             // 眠る・設定・見張りなど。様子の動きは残さない
        CHECK(m.clip == MOTION_STILL);
    }
    // 頼まれた動きは、様子が変わっても最後まで動き、そのときの様子に戻る
    {
        Motion m = {};
        m.neck_on = m.face_on = true;
        motion_idle(m, true);
        motion_mood(m, MOOD_THINKING);
        motion_play(m, find("shake"));
        int shake = m.clip;
        motion_mood(m, MOOD_REPLYING);
        run(m, 0.5f);
        CHECK(m.clip == shake && motion_acting(m));
        run(m, 6);
        CHECK(m.clip == MOTION_IDLE && !motion_acting(m));
    }
    // 服は、動きに関係なく、決めたものを着続ける
    {
        Motion m;
        CHECK(!motion_face(m).hood);
        m.hood = true;
        motion_idle(m, true);
        run(m, 20);
        CHECK(motion_face(m).hood);
    }
    // 口: 声の大きさで開き、速く開いてゆっくり閉じる。小さな声と無音は閉じ、大きな声でも開きすぎない
    {
        Motion m = {};
        run(m, 1);
        CHECK(motion_face(m).mouth == 0);
        motion_voice(m, 0.03f);   // 息や雑音くらい
        run(m, 0.5f);
        CHECK(motion_face(m).mouth == 0);
        motion_voice(m, 0.6f);
        run(m, 0.06f, 0.0116f);
        CHECK(motion_face(m).mouth > 0.3f);
        float hi = 0;
        motion_voice(m, 1);
        for (int i = 0; i < 300; i++) { motion_step(m, 0.0116f); hi = fmaxf(hi, motion_face(m).mouth); }
        CHECK(hi > 0.6f && hi <= 0.9f);
        float open = motion_face(m).mouth;
        motion_voice(m, 0);
        motion_step(m, 0.0116f);
        CHECK(motion_face(m).mouth > open * 0.6f);   // 閉じるのはゆっくり
        run(m, 0.5f, 0.0116f);
        CHECK(motion_face(m).mouth == 0);            // 黙ったら確実に閉じる
    }
    // 同じ大きさの声が続いても口は固まらず、決まった周期で同じ動きをくり返さない
    {
        Motion m = {};
        motion_voice(m, 0.5f);
        static float x[400];
        float lo = 1, hi = 0;
        for (float &v : x) { motion_step(m, 0.02f); v = motion_face(m).mouth; }
        for (int i = 50; i < 400; i++) { lo = fminf(lo, x[i]); hi = fmaxf(hi, x[i]); }
        CHECK(hi - lo > 0.2f);
        float closest = 1;   // 0.2〜3 秒ずらしたとき、いちばん重なる場合でも食い違いが残る
        for (int lag = 10; lag <= 150; lag++) {
            float d = 0;
            for (int i = 50; i + lag < 400; i++) d += fabsf(x[i] - x[i + lag]);
            closest = fminf(closest, d / (350 - lag));
        }
        CHECK(closest > 0.05f);
    }
    // 大きい声ほど大きく開く
    {
        Motion a = {}, b = {};
        motion_voice(a, 0.25f);
        motion_voice(b, 0.7f);
        float sa = 0, sb = 0;
        for (int i = 0; i < 300; i++) { motion_step(a, 0.02f); motion_step(b, 0.02f); sa += motion_face(a).mouth; sb += motion_face(b).mouth; }
        CHECK(sb > sa * 1.5f);
    }
    printf("motion: %s\n", s_bad ? "NG" : "ok");
    return s_bad != 0;
}
