// 動き（next/main/robot/motion.cpp）のテスト。顔と首が、1 つの定義からゆるく連動することを確かめる
#include "motion.h"
#include <math.h>
#include <stdio.h>

static int s_bad;
#define CHECK(c) do { if (!(c)) { printf("motion_test.cpp:%d: %s\n", __LINE__, #c); s_bad++; } } while (0)

static void run(Motion &m, float sec, float dt = 0.02f) {
    for (float t = 0; t < sec - dt / 2; t += dt) motion_step(m, dt);
}
static float deg(float rad) { return rad * 57.29578f; }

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
    printf("motion: %s\n", s_bad ? "NG" : "ok");
    return s_bad != 0;
}
