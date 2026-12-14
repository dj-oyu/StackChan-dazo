#include "lips.h"
#include <math.h>

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

LipFrame lips_pack(const FaceMouth &m) {
    const float f[6] = {m.open, m.wide, m.round, m.press, m.teeth, m.tongue};
    LipFrame o;
    for (int i = 0; i < 6; i++) o.v[i] = (int8_t)lroundf(f[i] * 100);
    return o;
}
FaceMouth lips_unpack(const LipFrame &f) {
    return {f.v[0] * 0.01f, f.v[1] * 0.01f, f.v[2] * 0.01f, f.v[3] * 0.01f, f.v[4] * 0.01f, f.v[5] * 0.01f};
}

// ---------- 読み上げ: 音素の並びから ----------
static bool sounds(const LipPhones &set, int32_t id) { return id >= set.first && id < set.first + set.count; }

static FaceMouth phone_mouth(const LipPhones &set, const int32_t *ids, int n, int i) {
    const int k = ids[i] - set.first, vowels = set.vowels + set.weak;
    const LipPhone &p = set.phone[k];
    if (k < set.vowels) return kMouths[p.shape];
    if (k < vowels) return mouth_mix(kMouths[MOUTH_N], kMouths[p.shape], p.mix);
    int next = MOUTH_N;   // 次の母音（なければ閉じる）
    for (int j = i + 1; j < n && j < i + 8; j++)
        if (ids[j] >= set.first && ids[j] < set.first + vowels) { next = set.phone[ids[j] - set.first].shape; break; }
    return mouth_mix(kMouths[next], kMouths[p.shape], p.mix);
}

int lips_track(const LipPhones &set, const int32_t *ids, const int32_t *frames, int n, LipFrame *out, int cap) {
    int total = 0;
    for (int i = 0; i < n; i++) total += frames[i];
    if (total > cap) return 0;
    // 音素と音素の間の区切り（とアクセントの印）は、次の音の始まり。sanoTTS の実際の音の切れ目は、音素の番号が始まるより平均 35 ms 早く、
    // 区切りの頭から半ばにあった。長い区切りは、間（ま）か文の初め・終わりなので、口を表情に戻し、次の音の kLead だけ前から作り始める
    static constexpr int kLead = 4, kHold = 3;
    const LipFrame rest = lips_pack(kMouths[MOUTH_REST]);
    LipFrame now = rest;
    int at = 0;
    for (int i = 0; i < n;) {
        int gap = 0, j = i;
        while (j < n && !sounds(set, ids[j])) gap += frames[j++];
        const LipFrame next = j < n ? lips_pack(phone_mouth(set, ids, n, j)) : rest;
        const bool pause = gap > kLead + kHold + 3 || i == 0 || j == n;
        for (int f = 0; f < gap; f++) out[at++] = !pause ? (f < gap / 2 ? now : next) : f >= gap - kLead ? next : f < kHold ? now : rest;
        if (j < n) for (int f = 0; f < frames[j]; f++) out[at++] = next;
        now = next, i = j + 1;
    }
    // 前後 1 つずつで、ならす。前後に同じだけなので、音に対して遅れない（唇を合わせる音は、長さが足りなくても必ず閉じきる）
    static constexpr int kK[3] = {1, 2, 1};
    LipFrame was = out[0];   // ならす前の、1 つ前
    for (int i = 0; i < total; i++) {
        const LipFrame cur = out[i], &next = out[i + 1 < total ? i + 1 : i];
        if (cur.v[3] < 100)
            for (int c = 0; c < 6; c++) out[i].v[c] = (int8_t)((kK[0] * was.v[c] + kK[1] * cur.v[c] + kK[2] * next.v[c]) / 4);
        was = cur;
    }
    return total;
}

void lips_loud(FaceMouth &m, float loud) {
    if (m.press >= 0.95f) return;   // 唇を合わせる音は、大きな声でも閉じる
    const float room = fminf(0.5f + 1.5f * m.open, 1);   // ん・っ は、響いていても控えめに
    m.open = 0.25f * m.open + 0.64f * room * powf(clamp01(loud), 0.45f);
}
float lips_peak(float peak, float level, float dt) { return fmaxf(fmaxf(level, 0.1f), peak * expf(-dt / 4)); }

float lips_distance(const FaceMouth &a, const FaceMouth &b) {
    const float o = a.open - b.open, w = 0.5f * (a.wide - b.wide), r = 0.4f * (a.round - b.round), t = 0.35f * (a.teeth - b.teeth), g = 0.3f * (a.tongue - b.tongue);
    return sqrtf(o * o + w * w + r * r + t * t + g * g);
}

// ---------- 鳴る音と同じ刻みの、口の記録 ----------
void lip_tape_put(LipTape &t, uint32_t at, const LipFrame *shape, float level) {
    t.peak = lips_peak(t.peak, level, (float)t.hop / t.rate);
    LipFrame &f = t.ring[at / t.hop % t.frames];
    if (!shape) { f.v[0] = -1; return; }   // 開きは負にならないので、形が分からない印に使う
    FaceMouth m = lips_unpack(*shape);
    lips_loud(m, level / t.peak);
    f = lips_pack(m);
}

bool lip_tape_pick(const LipTape &t, uint32_t start, int64_t from, int64_t until, int64_t end, FaceMouth *m) {
    const FaceMouth now = *m;
    float best = -1;
    for (int64_t at = from; best < 0 || at < until; at += t.hop) {
        FaceMouth f = {};   // 最後の音の先は、表情の口
        if (at < end) {
            const LipFrame &tape = t.ring[(start + (uint32_t)(at > 0 ? at : 0)) / t.hop % t.frames];
            if (tape.v[0] < 0) return false;
            f = lips_unpack(tape);
        }
        const float d = lips_distance(f, now);
        if (d > best) best = d, *m = f;
    }
    return true;
}

// ---------- 音素が分からない声: 声の大きさと乱数から ----------
static float rnd(Babble &b) {
    b.rng = b.rng * 1664525u + 1013904223u;
    return (float)(b.rng >> 8) / 16777216.0f;
}
// 割合の表から 1 つ選ぶ
struct Choice { uint8_t shape; float p; };
static int pick(Babble &b, const Choice *c) {
    float r = rnd(b);
    while ((r -= c->p) > 0) c++;
    return c->shape;
}
// 次の拍。日本語の拍の割合で、母音と、その頭の子音の口を選ぶ
static void next_mora(Babble &b) {
    static constexpr Choice kVowel[] = {{MOUTH_A, 0.29f}, {MOUTH_O, 0.22f}, {MOUTH_I, 0.19f}, {MOUTH_U, 0.12f}, {MOUTH_E, 0.12f}, {MOUTH_N, 1}};
    static constexpr Choice kOnset[] = {{MOUTH_R, 0.34f}, {MOUTH_S, 0.16f}, {MOUTH_M, 0.12f}, {MOUTH_W, 0.05f}, {MOUTH_REST, 1}};   // REST は、口の形を決めない子音か、母音だけの拍
    const int was = b.shape;
    b.shape = pick(b, kVowel);
    if (b.shape == was) b.shape = pick(b, kVowel);   // 同じ口が続くのは、本当の言葉より少なめに（動いて見えるように）
    b.onset = b.shape == MOUTH_N ? MOUTH_REST : pick(b, kOnset);
    b.t = 0, b.low = 9;
    b.len = 0.10f + 0.07f * rnd(b);
    if (rnd(b) < 0.15f) b.len += 0.12f;   // ときどき伸ばす（長い母音、文の終わり）
}

FaceMouth lips_babble(Babble &b, float level, float dt) {
    static constexpr float kGate = 0.035f, kOnsetSec = 0.045f;
    b.peak = lips_peak(b.peak, level, dt);
    const float loud = level / b.peak;   // この人の最近の声の山に対する、今の大きさ
    b.hush = level < kGate || loud < 0.1f ? b.hush + dt : 0;
    FaceMouth want = kMouths[MOUTH_REST];
    if (b.hush > 0.05f) b.len = 0;   // 途切れたら表情の口に戻し、次の声は拍の頭から
    else {
        b.t += dt;
        b.low = fminf(b.low, loud);
        const bool rise = b.t > 0.07f && loud > b.low * 1.5f + 0.08f;   // 声の谷を越えて大きくなった = 次の拍が始まった
        if (b.t >= b.len || rise) next_mora(b);
        want = kMouths[b.shape];
        if (b.t < kOnsetSec && b.onset != MOUTH_REST) want = mouth_mix(want, kMouths[b.onset], b.onset == MOUTH_M ? 1 : 0.75f);
        lips_loud(want, loud);
    }
    b.now = mouth_mix(b.now, want, 1 - expf(-dt / (b.hush > 0.05f ? 0.06f : 0.015f)));
    return b.now;
}
