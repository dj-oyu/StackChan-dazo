// 文字起こしの前後の処理（listen.h）。log-Mel は配布元（ayousanz/ralomi の esp32s3/firmware/main/features.cpp、
// Apache-2.0）と同じ計算を、esp-dsp を使わずに書いたもの。読みの表は同じ所の vocabulary.inc（157 個）
#include "voice/listen.h"
#include <math.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define LISTEN_PSRAM EXT_RAM_BSS_ATTR   // 内蔵 RAM は余裕がないので、表は PSRAM に置く（1 秒に 100 回しか使わない）
#else
#define LISTEN_PSRAM
#endif

namespace listen {

static constexpr int kBins = kFft / 2 + 1;
LISTEN_PSRAM static float s_window[kWindow];
LISTEN_PSRAM static float s_cos[kFft / 2], s_sin[kFft / 2];
LISTEN_PSRAM static float s_weight[2 * kBins];   // フィルターの重みを続けて並べる（1 つの周波数は 2 つのフィルターまでに入る）
LISTEN_PSRAM static float s_re[kFft], s_im[kFft];
static short s_start[kMel], s_len[kMel], s_at[kMel];   // フィルターごとの最初の周波数、数、s_weight の中の位置
static bool s_ready;

void mel_init() {
    if (s_ready) return;
    const double pi = 3.14159265358979323846;
    for (int n = 0; n < kWindow; n++) s_window[n] = (float)(0.5 - 0.5 * cos(2 * pi * n / kWindow));   // 周期的な Hann
    for (int k = 0; k < kFft / 2; k++) s_cos[k] = (float)cos(2 * pi * k / kFft), s_sin[k] = (float)sin(2 * pi * k / kFft);
    auto mel = [](double hz) { return 2595.0 * log10(1.0 + hz / 700.0); };
    auto hz = [](double m) { return 700.0 * (pow(10.0, m / 2595.0) - 1.0); };
    double edge[kMel + 2];
    for (int i = 0; i < kMel + 2; i++) edge[i] = hz(mel(20) + (mel(kRate / 2) - mel(20)) * i / (kMel + 1));
    int at = 0;
    for (int m = 0; m < kMel; m++) {
        s_start[m] = -1, s_len[m] = 0, s_at[m] = (short)at;
        for (int k = 0; k < kBins; k++) {
            double f = (kRate / 2.0) * k / (kBins - 1);
            double w = fmin((f - edge[m]) / (edge[m + 1] - edge[m]), (edge[m + 2] - f) / (edge[m + 2] - edge[m + 1]));
            if (w <= 0) continue;
            if (s_start[m] < 0) s_start[m] = (short)k;
            s_weight[at++] = (float)w, s_len[m]++;
        }
    }
    s_ready = true;
}

void mel_reset(Mel &m) { m.have = 0; }

// 512 点の FFT（基数 2、その場で）。s_re・s_im に窓をかけたフレームを入れて呼ぶ
static void fft() {
    for (int i = 1, j = 0; i < kFft; i++) {   // ビットを逆順にした並びに入れ替える
        int bit = kFft >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j |= bit;
        if (i < j) {
            float t = s_re[i]; s_re[i] = s_re[j]; s_re[j] = t;
            t = s_im[i]; s_im[i] = s_im[j]; s_im[j] = t;
        }
    }
    for (int len = 2; len <= kFft; len <<= 1) {
        int step = kFft / len;
        for (int i = 0; i < kFft; i += len) {
            for (int k = 0; k < len / 2; k++) {
                float c = s_cos[k * step], s = -s_sin[k * step];
                float *ar = &s_re[i + k], *ai = &s_im[i + k], *br = &s_re[i + k + len / 2], *bi = &s_im[i + k + len / 2];
                float tr = *br * c - *bi * s, ti = *br * s + *bi * c;
                *br = *ar - tr, *bi = *ai - ti;
                *ar += tr, *ai += ti;
            }
        }
    }
}

static void frame(const float *x, float *out, float *db) {
    double sum = 0;
    for (int n = 0; n < kFft; n++) {
        s_re[n] = n < kWindow ? x[n] * s_window[n] : 0;
        s_im[n] = 0;
        if (n < kWindow) sum += (double)x[n] * x[n];
    }
    if (db) *db = (float)(10 * log10(sum / kWindow + 1e-12));
    fft();
    for (int k = 0; k < kBins; k++) s_re[k] = s_re[k] * s_re[k] + s_im[k] * s_im[k];   // パワー（前半だけ使う）
    for (int m = 0; m < kMel; m++) {
        float e = 0;
        for (int i = 0; i < s_len[m]; i++) e += s_re[s_start[m] + i] * s_weight[s_at[m] + i];
        out[m] = logf(e > 1e-10f ? e : 1e-10f);
    }
}

int mel_push(Mel &m, const int16_t *pcm, int n, float *out, float *db, int max) {
    int frames = 0;
    for (int i = 0; i < n && frames < max; i++) {
        m.buf[m.have++] = pcm[i] / 32768.0f;
        if (m.have < kWindow) continue;
        frame(m.buf, out + frames * kMel, db ? db + frames : nullptr);
        frames++;
        memmove(m.buf, m.buf + kHop, (kWindow - kHop) * sizeof(float));
        m.have = kWindow - kHop;
    }
    return frames;
}

void ep_reset(Endpoint &e) { e = {}; }

Ep ep_step(Endpoint &e, float db) {
    e.frames++;
    if (db > kSilentDb) e.hist[db < 0 ? (int)(db + 100) : 99]++;
    if (!e.known && db > kSilentDb) e.floor = db, e.known = true;   // 聞き始めは、まだ話していない（始めた直後の無音は飛ばす）
    bool loud = e.known && db > e.floor + kMarginDb && db > kFloorDb;
    if (loud) {
        e.loud++;
    } else {   // 周りの音は、下がるときはすぐ、上がるときはゆっくり（1 秒に 5 dB）追う
        e.loud = 0;
        if (e.known && db > kSilentDb) e.floor = db < e.floor ? db : fminf(e.floor + 0.05f, db);
    }
    if (!e.spoke && e.loud >= kOnsetFrames) e.spoke = true, e.quiet = 0;
    if (e.spoke) e.quiet = loud ? 0 : e.quiet + 1;
    if (e.spoke && (e.quiet >= kEndFrames || e.frames >= kMaxFrames)) return EP_END;
    if (!e.spoke && e.frames >= kWaitFrames) return EP_SILENT;
    return EP_MORE;
}

float ep_offset(const Endpoint &e) {
    int n = 0;
    for (int c : e.hist) n += c;
    float level = kQuietDb;
    for (int i = 99, k = (n * kLevelPercent + 99) / 100, got = 0; n && i >= 0; i--)   // 大きいほうから数える
        if ((got += e.hist[i]) >= k) {
            level = i - 99.5f;
            break;
        }
    return fminf(kTargetDb - level, kMaxBoostDb) * logf(10.0f) / 10;
}

static const char *const kVocab[kTokens] = {
    "", "",   // 空白、不明
    "あ", "い", "う", "え", "お", "か", "き", "く", "け", "こ", "が", "ぎ", "ぐ", "げ", "ご", "さ", "し", "す", "せ", "そ",
    "ざ", "じ", "ず", "ぜ", "ぞ", "た", "ち", "つ", "て", "と", "だ", "ぢ", "づ", "で", "ど", "な", "に", "ぬ", "ね", "の",
    "は", "ひ", "ふ", "へ", "ほ", "ば", "び", "ぶ", "べ", "ぼ", "ぱ", "ぴ", "ぷ", "ぺ", "ぽ", "ま", "み", "む", "め", "も",
    "や", "ゆ", "よ", "ら", "り", "る", "れ", "ろ", "わ", "を", "ん", "っ", "ー",
    "きゃ", "きゅ", "きょ", "きぇ", "ぎゃ", "ぎゅ", "ぎょ", "ぎぇ", "しゃ", "しゅ", "しょ", "しぇ", "じゃ", "じゅ", "じょ", "じぇ",
    "ちゃ", "ちゅ", "ちょ", "ちぇ", "ぢゃ", "ぢゅ", "ぢょ", "にゃ", "にゅ", "にょ", "にぇ", "ひゃ", "ひゅ", "ひょ", "ひぇ",
    "びゃ", "びゅ", "びょ", "びぇ", "ぴゃ", "ぴゅ", "ぴょ", "ぴぇ", "みゃ", "みゅ", "みょ", "みぇ", "りゃ", "りゅ", "りょ", "りぇ",
    "いぇ", "うぃ", "うぇ", "うぉ", "くぁ", "くぃ", "くぇ", "くぉ", "ぐぁ", "ぐぃ", "ぐぇ", "ぐぉ", "すぃ", "ずぃ",
    "つぁ", "つぃ", "つぇ", "つぉ", "てぃ", "てゅ", "とぅ", "でぃ", "でゅ", "どぅ", "ふぁ", "ふぃ", "ふぇ", "ふぉ", "ふゅ",
    "ゔ", "ゔぁ", "ゔぃ", "ゔぇ", "ゔぉ", "ゔゅ",
};

const char *ctc_token(int id) { return id >= 0 && id < kTokens ? kVocab[id] : ""; }

static float lse(float a, float b) {   // log(e^a + e^b)。-INFINITY も受ける
    float m = fmaxf(a, b);
    return m == -INFINITY ? m : m + log1pf(expf(fminf(a, b) - m));
}

void beam_reset(Beam &b) {
    b.n = 1;
    b.hyp[0] = {};
    b.hyp[0].word = kHotWords, b.hyp[0].pnb = -INFINITY;
}

bool beam_hotword(Beam &b, const char *kana) {
    if (b.hots == kHotWords) return false;
    uint8_t *w = b.hot[b.hots], n = 0;
    while (*kana) {   // 長いほうの字（「ちゃ」など）から合わせる
        int best = 0;
        size_t len = 0;
        for (int i = 2; i < kTokens; i++) {
            size_t k = strlen(kVocab[i]);
            if (k > len && strncmp(kana, kVocab[i], k) == 0) best = i, len = k;
        }
        if (!best || n == kHotLen) return false;
        w[n++] = (uint8_t)best, kana += len;
    }
    b.hot_len[b.hots++] = n;
    return n > 0;
}

// 字 c を足したときのホットワードの得点。外れたら途中の得点は捨て、c から始まる語があれば合わせ直す
static void hot_advance(const Beam &b, Hyp &h, int c) {
    if (h.word < kHotWords && b.hot[h.word][h.pos] == c) {
        h.part += kHotBonus;
        if (++h.pos == b.hot_len[h.word]) h.done += h.part, h.part = 0, h.word = kHotWords;
        return;
    }
    h.word = kHotWords, h.part = 0;
    for (int w = 0; w < b.hots; w++)
        if (b.hot[w][0] == c) {
            h.part = kHotBonus, h.word = (uint8_t)w, h.pos = 1;
            if (b.hot_len[w] == 1) h.done += h.part, h.part = 0, h.word = kHotWords;
            return;
        }
}

static void beam_add(Beam &b, int &n, const Hyp &from, int c, float pb, float pnb) {
    int len = from.len + (c >= 0);
    if (len > kBeamLen) return;
    for (int i = 0; i < n; i++) {   // 同じ読みになる道はまとめる
        Hyp &e = b.next[i];
        if (e.len == len && (c < 0 ? memcmp(e.tok, from.tok, len) == 0
                                   : e.tok[len - 1] == c && memcmp(e.tok, from.tok, len - 1) == 0)) {
            e.pb = lse(e.pb, pb), e.pnb = lse(e.pnb, pnb);
            return;
        }
    }
    Hyp &e = b.next[n++];
    e = from;
    e.pb = pb, e.pnb = pnb;
    if (c >= 0) e.tok[e.len++] = (uint8_t)c, hot_advance(b, e, c);
}

void beam_step(Beam &b, const float *logit) {
    float m = logit[0], sum = 0, lp[kTokens];
    for (int i = 1; i < kTokens; i++) m = fmaxf(m, logit[i]);
    for (int i = 0; i < kTokens; i++) sum += expf(logit[i] - m);
    for (int i = 0; i < kTokens; i++) lp[i] = logit[i] - m - logf(sum);
    int top[kBeamTop], k = 0;   // 確率の高い kBeamTop 個だけ見る（空白も入る）
    for (int i = 0; i < kTokens; i++) {
        if (k == kBeamTop && lp[i] <= lp[top[k - 1]]) continue;
        int j = k < kBeamTop ? k++ : k - 1;
        for (; j > 0 && lp[top[j - 1]] < lp[i]; j--) top[j] = top[j - 1];
        top[j] = i;
    }
    int n = 0;
    for (int h = 0; h < b.n; h++) {
        const Hyp &p = b.hyp[h];
        float all = lse(p.pb, p.pnb);
        int last = p.len ? p.tok[p.len - 1] : -1;
        for (int t = 0; t < k; t++) {
            int c = top[t];
            if (c == 0) beam_add(b, n, p, -1, all + lp[c], -INFINITY);
            else if (c == last) beam_add(b, n, p, -1, -INFINITY, p.pnb + lp[c]), beam_add(b, n, p, c, -INFINITY, p.pb + lp[c]);
            else if (c > 1) beam_add(b, n, p, c, -INFINITY, all + lp[c]);
        }
    }
    auto score = [](const Hyp &h) { return lse(h.pb, h.pnb) + h.done + h.part; };
    b.n = 0;
    for (int i = 0; i < n; i++) {   // よいほうから kBeam 個
        float s = score(b.next[i]);
        if (b.n == kBeam && s <= score(b.hyp[kBeam - 1])) continue;
        int j = b.n < kBeam ? b.n++ : kBeam - 1;
        for (; j > 0 && score(b.hyp[j - 1]) < s; j--) b.hyp[j] = b.hyp[j - 1];
        b.hyp[j] = b.next[i];
    }
}

void beam_text(const Beam &b, char *out, size_t cap) {
    int best = 0;   // 合わせている途中のホットワードは数えない
    for (int i = 1; i < b.n; i++)
        if (lse(b.hyp[i].pb, b.hyp[i].pnb) + b.hyp[i].done > lse(b.hyp[best].pb, b.hyp[best].pnb) + b.hyp[best].done) best = i;
    size_t n = 0;
    out[0] = '\0';
    for (int i = 0; b.n && i < b.hyp[best].len; i++) {
        const char *s = kVocab[b.hyp[best].tok[i]];
        size_t k = strlen(s);
        if (n + k >= cap) break;
        memcpy(out + n, s, k + 1), n += k;
    }
}

}  // namespace listen
