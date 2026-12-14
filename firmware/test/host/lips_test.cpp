// 口パクの時間の動きと、画面との時刻合わせ（agent/components/lipsync）のテスト。音素の並びと声の大きさから、口がいつどう動くか
#include "lip_aim.h"
#include "lips.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <initializer_list>

static int s_bad;
#define CHECK(c) do { if (!(c)) { printf("lips_test.cpp:%d: %s\n", __LINE__, #c); s_bad++; } } while (0)

int main() {
    // 「かまか」: ^ _ k _ a _ m _ a _ k _ a _ $（区切りは 2 こまずつ、文の初めと終わりは長い）
    {
        const int32_t ids[] = {1, 0, 25, 0, 10, 0, 51, 0, 10, 0, 25, 0, 10, 0, 2}, len[] = {5, 10, 3, 2, 6, 2, 4, 2, 6, 2, 3, 2, 6, 10, 5};
        static LipFrame out[128];
        const int n = lips_track(kSanoTtsPhones, ids, len, 15, out, 128);
        int sum = 0, at[15];
        for (int i = 0; i < 15; i++) at[i] = sum, sum += len[i];
        CHECK(n == sum);
        CHECK(lips_track(kSanoTtsPhones, ids, len, 15, out, 20) == 0);   // 入りきらなければ作らない
        lips_track(kSanoTtsPhones, ids, len, 15, out, 128);
        const auto open = [&](int i) { return lips_unpack(out[i]).open; };
        CHECK(open(0) == 0 && open(n - 1) == 0);               // 文の前後は、表情の口
        for (int v : {4, 8, 12}) CHECK(open(at[v] + 3) > 0.9f);   // あ
        for (int i = at[6]; i < at[6] + len[6]; i++) CHECK(open(i) == 0 && lips_unpack(out[i]).press == 1);   // m は必ず閉じきる
        float low = 1;
        for (int i = at[9]; i < at[12]; i++) low = fminf(low, open(i));
        CHECK(low < 0.85f);                                     // 同じ母音が続いても、拍の間で閉じかける
    }
    // 詰めて戻しても、ほぼ同じ
    for (const FaceMouth &m : kMouths) CHECK(lips_distance(m, lips_unpack(lips_pack(m))) < 0.02f);
    // 開きは声の大きさに付いてくる。唇を合わせる音は、大きな声でも閉じる
    {
        float last = -1;
        for (int i = 0; i <= 10; i++) {
            FaceMouth m = kMouths[MOUTH_A];
            lips_loud(m, i * 0.1f);
            CHECK(m.open > last && m.open <= 1 && m.wide == kMouths[MOUTH_A].wide);
            last = m.open;
        }
        CHECK(last > 0.8f);
        FaceMouth m = kMouths[MOUTH_M];
        lips_loud(m, 1);
        CHECK(m.open == 0);
    }
    // 乱数の口: 強弱のある声で、強いところほど開き、同じ動きをくり返さず、黙れば閉じる
    {
        Babble b;
        float loud = 0, soft = 0, width_lo = 1, width_hi = -1;
        for (int i = 0; i < 6000; i++) {
            const bool up = i / 8 % 2;
            const FaceMouth m = lips_babble(b, up ? 0.5f : 0.1f, 0.0116f);
            if (i % 8 >= 4) (up ? loud : soft) += m.open;
            width_lo = fminf(width_lo, m.wide), width_hi = fmaxf(width_hi, m.wide);
            CHECK(m.open >= 0 && m.open <= 1);
        }
        CHECK(loud > soft * 1.5f && width_lo < -0.3f && width_hi > 0.5f);
        for (int i = 0; i < 60; i++) lips_babble(b, 0, 0.0116f);
        CHECK(lips_distance(b.now, {}) < 0.01f);
    }
    // 口の記録: 見えている間に鳴る所から、今の口といちばん違う形を取る。番号が 2^32 で一周しても同じ
    for (uint32_t start : {0u, 0u - 4 * 256u}) {
        static LipFrame ring[16];
        LipTape tape = {ring, 16, 256, 22050};
        const LipFrame a = lips_pack(kMouths[MOUTH_A]), m = lips_pack(kMouths[MOUTH_M]);
        for (int i = 0; i < 10; i++) lip_tape_put(tape, start + i * 256, i == 4 ? &m : &a, 0.5f);
        FaceMouth now = {0.9f, 0, 0, 0, 0, 0};
        CHECK(lip_tape_pick(tape, start, 2 * 256, 7 * 256, 10 * 256, &now) && now.open == 0 && now.press == 1);   // 間の m を飛ばさない
        CHECK(lip_tape_pick(tape, start, 2 * 256, 7 * 256, 10 * 256, &now) && now.open > 0.8f);                   // 閉じていれば、開いた口
        CHECK(lip_tape_pick(tape, start, 11 * 256, 11 * 256, 10 * 256, &now) && now.open == 0 && now.press == 0);   // 音の先は、表情の口
        lip_tape_put(tape, start + 5 * 256, nullptr, 0.5f);
        CHECK(!lip_tape_pick(tape, start, 4 * 256, 7 * 256, 10 * 256, &now));   // 形の分からない所
    }
    // 時刻合わせ: 遅れを覚えると、口は音より lead だけ先に見える。口だけと全部とで、遅れが違っても
    {
        LipAim aim = {.sound_us = 7000};
        LipReport r = {};
        int64_t t = 1000000;
        for (int i = 0; i < 400; i++, t += 33000) {
            const bool full = i % 3 == 0;
            const LipWindow w = lip_aim(aim, t, full);
            CHECK(w.until > w.from);
            if (i == 200) aim.n = 0;   // 覚え終わってからを測る
            CHECK(!lip_seen(aim, t + (full ? 45000 : 12000), true, &r));
        }
        lip_aim(aim, t, false);
        CHECK(lip_seen(aim, t + 12000, false, &r));
        CHECK(fabsf(r.off_ms + 40) < 1.5f && fabsf(r.fps - 30.3f) < 1);
        CHECK(llabs(aim.lag_us[0] - 12000) < 100 && llabs(aim.lag_us[1] - 45000) < 100);
        CHECK(!lip_seen(aim, t + 20000, false, &r));   // 知らせるのは 1 回だけ
    }
    printf("lips: %s\n", s_bad ? "NG" : "ok");
    return s_bad != 0;
}
