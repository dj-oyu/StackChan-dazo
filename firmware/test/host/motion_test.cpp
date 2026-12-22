// 動き（agent/main/robot/motion.cpp）のテスト。顔と首が、1 つの定義からゆるく連動することを確かめる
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
    {
        Motion m = {};
        m.sg90 = m.neck_on = m.face_on = true;
        motion_idle(m, true);
        auto beat = [&](int i) {
            motion_beat(m, i);
            m.beat_flip = m.beat_time = m.beat_size = 1;
            run(m, 0.1f);
        };
        beat(1);
        CHECK(m.yaw.goal <= -19 && m.yaw.goal >= -22);
        CHECK(m.pitch.goal == kPitchMin);
        beat(3);
        CHECK(m.pitch.goal >= kPitchMin + 9);
        beat(6);
        CHECK(m.yaw.goal == 0 && m.pitch.goal == kPitchMin);
        beat(2);
        CHECK(m.yaw.goal == 0);
        m.neck_on = false;
        motion_aim(m, 10, 24);
        beat(1);
        CHECK(m.yaw.goal == 10 && m.pitch.goal == 24);
    }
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
        for (int i = 0; i < 9000; i++) {   // 3 分（間は乱数で選ぶので、左右の両方を見るまで少し長く見る）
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
    // 待機の動きは、乱数で選んだ間をつなぐ。種が違えば並びが違い、10 分見ればどの間も出て、首は範囲と速さを守る。
    // まばたきの間も乱数（ときどき続けて 2 回）。漫符も、間に合わせていくつも出る
    {
        int seen[64] = {}, differ = 0, marks[MARKS] = {};
        float gap_lo = 9, gap_hi = 0;
        for (uint32_t seed = 1; seed <= 4; seed++) {
            Motion m = {}, n = {};
            m.rng = seed, n.rng = seed + 100;
            m.clip = n.clip = MOTION_IDLE;
            m.neck_on = m.face_on = n.neck_on = n.face_on = true;
            float prev = m.yaw.neck, since = 0;
            for (int i = 0; i < 30000; i++) {
                motion_step(m, 0.02f), motion_step(n, 0.02f);
                seen[m.beat] = 1, differ += m.beat != n.beat, marks[motion_face(m).mark] = 1;
                CHECK(fabsf(m.yaw.neck - prev) / 0.02f < 45 && fabsf(m.yaw.neck) < 22);
                prev = m.yaw.neck, since += 0.02f;
                if (m.blink_t < 0.02f && i) gap_lo = fminf(gap_lo, since), gap_hi = fmaxf(gap_hi, since), since = 0;
            }
        }
        int k = 0;
        while (seen[k]) k++;
        CHECK(k >= 21 && differ > 1000 && gap_lo < 0.6f && gap_hi > 5);
        CHECK(marks[MARK_NONE] && marks[MARK_NOTE] && marks[MARK_SLEEP] && marks[MARK_SHY] && marks[MARK_DIZZY] && marks[MARK_HEART]);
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
    // 頼まれた動き（robot_motion）: 名前はどれも違う。首の範囲と速さを守り、1 回で終わって元に戻り、見て分かる（乱数を変えて、グループの動きを全部試す）
    for (int i = 0; motion_name(i); i++) for (int k = 0; k < 12; k++) {
        for (int j = 0; j < i; j++) CHECK(strcmp(motion_name(i), motion_name(j)) != 0);
        Motion m = {};
        m.neck_on = m.face_on = true, m.rng = 1 + k * 7919;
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
        CHECK(find("backflip") < 0 && find("gloom") < 0 && find("mischief") >= 0);   // 気持ちは、1 つずつの動きではなくグループで頼む
    }
    // 暗くなるエモート: gloom・scheme・glare だけ顔が暗くなる。なめらかに暗くなり、終われば明るさと頭の傾きが戻る。顔を持たなければ暗くしない
    for (int i = 0; motion_name(i); i++) for (int k = 0; k < 24; k++) {
        Motion m = {}; m.neck_on = true, m.face_on = k & 1, m.rng = 1 + k * 7919; motion_play(m, i);
        const char *clip = motion_clip_name(m);
        bool dark = m.face_on && (!strcmp(clip, "gloom") || !strcmp(clip, "scheme") || !strcmp(clip, "glare"));
        float top = 0, jump = 0, s = 0;
        for (; motion_acting(m); s = motion_face(m).shadow) { motion_step(m, 0.02f); top = fmaxf(top, motion_face(m).shadow); jump = fmaxf(jump, fabsf(motion_face(m).shadow - s)); }
        run(m, 1.5f);
        CHECK((dark ? top > 0.6f : top == 0) && jump < 0.08f && motion_face(m).shadow < 0.02f && fabsf(motion_face(m).roll) < 0.01f && motion_face(m).blush < 0.01f);
    }
    // 気持ちの名前は、そのグループの動きからランダムに 1 つ選ぶ。今やっている動きとは違うものにし、どの動きも出てくる
    static const char *const GROUP[][4] = {{"happy", "happy", "beam", "bounce"}, {"sad", "sad", "gloom", "sigh"}, {"angry", "angry", "pout", "glare"},
                                           {"doubt", "doubt", "tilt", "ponder"}, {"sleepy", "sleepy", "doze"}, {"mischief", "scheme", "smirk"}};
    for (auto &g : GROUP) {
        Motion m = {}; m.neck_on = m.face_on = true;
        int n = 0, seen = 0;
        while (n < 3 && g[n + 1]) n++;
        for (int k = 0; k < 60; k++) {
            const char *was = motion_acting(m) ? motion_clip_name(m) : "";
            motion_play(m, find(g[0]));
            int j = 0;
            while (j < n && strcmp(motion_clip_name(m), g[j + 1])) j++;
            CHECK(j < n && strcmp(motion_clip_name(m), was) != 0);
            seen |= 1 << j;
            run(m, 0.3f);
        }
        CHECK(seen == (1 << n) - 1);
    }
    // 気持ちの動きには、頭の傾きと、グループに合えば頬の赤みを、乱数で重ねる（重ねないこともある）。動作には重ねない
    for (int i = 0; motion_name(i); i++) {
        bool feel = false, may_blush = !strcmp(motion_name(i), "happy") || !strcmp(motion_name(i), "angry") || !strcmp(motion_name(i), "mischief");
        for (auto &g : GROUP) feel |= !strcmp(g[0], motion_name(i));
        int left = 0, right = 0, red = 0, plain = 0;
        Motion m = {}; m.face_on = true;
        for (int k = 0; k < 80; k++) { motion_play(m, i); left += m.add_roll < 0; right += m.add_roll > 0; red += m.add_blush > 0; plain += m.add_roll == 0 && m.add_blush == 0; }
        CHECK(feel ? left && right && plain : !left && !right && !red);
        CHECK(may_blush ? red && red < 80 : !red);
    }
    {   // 重ねた赤みは顔に出て、動きが終われば消える
        Motion m = {}; m.face_on = true;
        float top = 0;
        for (int k = 0; k < 80 && m.add_blush == 0; k++) motion_play(m, find("happy"));
        while (motion_acting(m)) { motion_step(m, 0.02f); top = fmaxf(top, motion_face(m).blush); }
        run(m, 1.5f);
        CHECK(top > 0.2f && motion_face(m).blush < 0.01f);
    }
    {   // 小首をかしげる動きでは、画面の頭が傾く
        Motion m = {}; m.face_on = true;
        float roll = 0;
        for (int k = 0; k < 60 && roll < 0.15f; k++) { motion_play(m, find("doubt")); for (int t = 0; t < 100; t++) { motion_step(m, 0.02f); roll = fmaxf(roll, fabsf(motion_face(m).roll)); } }
        CHECK(roll > 0.15f);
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
        CHECK(motion_face(m).mouth.open == 0);
        motion_voice(m, 0.03f);   // 息や雑音くらい
        run(m, 0.5f);
        CHECK(motion_face(m).mouth.open == 0);
        motion_voice(m, 0.6f);
        float hi = 0;
        motion_voice(m, 1);
        for (int i = 0; i < 300; i++) { motion_step(m, 0.0116f); hi = fmaxf(hi, motion_face(m).mouth.open); }
        CHECK(hi > 0.6f && hi <= 1);
        motion_voice(m, 0);
        run(m, 0.5f, 0.0116f);
        CHECK(motion_face(m).mouth.open < 0.01f);         // 黙ったら閉じる
    }
    // 同じ大きさの声が続いても口は固まらず、決まった周期で同じ動きをくり返さない
    {
        Motion m = {};
        motion_voice(m, 0.5f);
        static float x[400];
        float lo = 1, hi = 0;
        for (float &v : x) { motion_step(m, 0.02f); v = motion_face(m).mouth.open; }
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
    // 同じ人の声の中では、大きいところほど大きく開く。声の小さい人でも、その人なりの山に合わせて開く
    {
        Motion m = {}, q = {};
        float soft = 0, loud = 0, quiet = 0;
        for (int i = 0; i < 2000; i++) {
            const bool up = i / 25 % 2;   // 0.5 秒ごとに強弱
            motion_voice(m, up ? 0.7f : 0.15f), motion_voice(q, up ? 0.2f : 0.05f);
            motion_step(m, 0.02f), motion_step(q, 0.02f);
            (up ? loud : soft) += motion_face(m).mouth.open, quiet += up ? motion_face(q).mouth.open : 0;
        }
        CHECK(loud > soft * 1.3f && quiet > loud * 0.8f);
    }
    // 待機の口: 笑う・おしゃべりの間は、声がなくても口が動く。声が来たら声に合わせ、顔の持ち主がほかにいれば動かさない
    {
        bool laugh = false, talk = false, sad_smile = false;
        Motion m = {};
        m.clip = MOTION_IDLE, m.neck_on = m.face_on = true;
        float lo = 1, hi = 0;
        FaceEmotion was = FACE_NEUTRAL;
        for (int i = 0; i < 60000; i++) {   // 20 分
            motion_step(m, 0.02f);
            const float o = motion_face(m).mouth.open;
            CHECK(o >= 0 && o <= 1);
            if (motion_lively(m)) lo = fminf(lo, o), hi = fmaxf(hi, o);
            laugh |= m.act == 2, talk |= m.act == 1;
            sad_smile |= was == FACE_SAD && m.emotion == FACE_HAPPY && m.act;
            was = m.emotion;
        }
        CHECK(laugh && talk && sad_smile && lo < 0.1f && hi > 0.7f);
        motion_voice(m, 0.5f);
        for (int i = 0; i < 20000; i++) { motion_step(m, 0.02f); CHECK(!motion_lively(m)); }
        motion_voice(m, 0);
        m.face_on = false;
        run(m, 1);
        for (int i = 0; i < 20000; i++) { motion_step(m, 0.02f); CHECK(motion_face(m).mouth.open < 0.01f); }
    }
    // 会話の間の顔（持ち主は Status）。段ごとに型を変える。首は持たないので、画面の頭と目だけで動く
    {
        Motion m = {};
        m.face_on = true;
        bool doubt = false, happy = false;
        float lo = 99, hi = -99, turn = 0;
        motion_status(m, STATUS_THINK);   // 考えている: 首をかしげて上のほうを見る
        for (int i = 0; i < 250; i++) { motion_step(m, 0.02f); doubt |= m.emotion == FACE_DOUBT; turn = fmaxf(turn, fabsf(m.yaw.head)); }
        CHECK(doubt && turn > 5 && m.yaw.neck == 0 && m.pitch.neck == kPitchMin);
        motion_status(m, STATUS_HEAR);    // 声が来ている: うんうんと小さくうなずく
        run(m, 0.5f);
        for (int i = 0; i < 150; i++) { motion_step(m, 0.02f); lo = fminf(lo, m.pitch.head); hi = fmaxf(hi, m.pitch.head); doubt |= m.emotion == FACE_DOUBT; }
        CHECK(hi - lo > 4 && m.pitch.neck == kPitchMin);
        motion_status(m, STATUS_LISTEN);  // 声を待っている: 相手を見上げて、にこやか
        for (int i = 0; i < 150; i++) { motion_step(m, 0.02f); happy |= m.emotion == FACE_HAPPY; }
        CHECK(happy && m.pitch.head > 3);
        motion_status(m, STATUS_SPEAK);   // 喋っている: にこやか
        run(m, 1);
        CHECK(m.emotion == FACE_HAPPY);
        motion_play(m, find("nod"));      // 頼まれた動きは止めない
        motion_status(m, STATUS_THINK);
        CHECK(motion_acting(m));
        while (motion_acting(m)) motion_step(m, 0.02f);
        CHECK(m.clip == MOTION_THINK);    // 終わったら、今の段の型に戻る
        motion_status(m, STATUS_NONE);    // 会話が終われば、待機に戻る
        CHECK(m.clip == MOTION_STILL);
    }
    // 電池の残量は、入れた値がそのまま頭の目盛りに届く。入れる前は満タン
    {
        Motion m = {};
        CHECK(motion_face(m).battery == 1 && motion_face(m).charge == CHARGE_NONE);
        m.battery = 0.4f, m.charge = CHARGE_ON;
        motion_step(m, 0.02f);
        CHECK(motion_face(m).battery == 0.4f && motion_face(m).charge == CHARGE_ON);
    }
    printf("motion: %s\n", s_bad ? "NG" : "ok");
    return s_bad != 0;
}
