// 25 kHz → 16 kHz（pcm.h）
#include "devices/pcm.h"
#include <math.h>
#include <string.h>

static float s_h[kPcmUp * kPcmTaps];   // 400 kHz（25 kHz × 16）での低域通過の係数。16 倍して、0 を挟んだ分を戻す
static bool s_ready;

static void make_table() {
    constexpr int n = kPcmUp * kPcmTaps;
    const double pi = 3.14159265358979323846, fc = 7000.0 / (25000.0 * kPcmUp), mid = (n - 1) / 2.0;
    for (int j = 0; j < n; j++) {
        double t = j - mid, s = t == 0 ? 2 * fc : sin(2 * pi * fc * t) / (pi * t);
        double w = 0.42 - 0.5 * cos(2 * pi * j / (n - 1)) + 0.08 * cos(4 * pi * j / (n - 1));
        s_h[j] = (float)(s * w * kPcmUp);
    }
    s_ready = true;
}

void pcm_down25_reset(PcmDown25 &d) {
    if (!s_ready) make_table();
    memset(d.h, 0, sizeof d.h);
    d.phase = 0;
}

int pcm_down25(PcmDown25 &d, const int16_t *in, int n, int16_t *out) {
    int made = 0;
    for (int i = 0; i < n; i++) {
        memmove(d.h + 1, d.h, (kPcmTaps - 1) * sizeof *d.h);
        d.h[0] = in[i];
        for (; d.phase < kPcmUp; d.phase += kPcmDown) {   // 16 倍に広げた位置で 25 ごとに 1 つ取る
            float acc = 0;
            for (int k = 0; k < kPcmTaps; k++) acc += s_h[d.phase + k * kPcmUp] * d.h[k];
            out[made++] = (int16_t)(acc > 32767 ? 32767 : acc < -32768 ? -32768 : lrintf(acc));
        }
        d.phase -= kPcmUp;
    }
    return made;
}

void pcm_ref_reset(PcmRef &r) { r.tail = r.head; }

void pcm_ref_push(PcmRef &r, const int16_t *p, int n) {
    uint32_t h = r.head, room = kPcmRef - (h - r.tail);
    if ((uint32_t)n > room) n = (int)room;
    for (int i = 0; i < n; i++) r.s[h++ % kPcmRef] = p[i];
    r.head = h;
}

int16_t pcm_ref_pop(PcmRef &r) {
    uint32_t t = r.tail;
    if (t == r.head) return 0;
    int16_t v = r.s[t % kPcmRef];
    r.tail = t + 1;
    return v;
}
