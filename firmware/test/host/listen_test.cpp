// 文字起こしの前後の処理（agent/main/voice/listen.cpp）のテスト: log-Mel、話し終わりの検出、CTC の読み出し（ビーム探索）。
// 読み上げの字幕（agent/main/voice/caption.h）: 原文の文の切り方と、聞こえている位置から出す文を選ぶところ
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include "devices/audio_memory.h"
#include "voice/caption.h"
#include "voice/listen.h"

using namespace listen;
static int s_failed;
#define CHECK(c) \
    do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); s_failed++; } } while (0)

// 答え合わせの相手: 定義どおりの DFT（double）と、features.py と同じフィルター
static void slow_mel(const int16_t *pcm, float *out) {
    const double pi = 3.14159265358979323846;
    auto mel = [](double hz) { return 2595.0 * log10(1.0 + hz / 700.0); };
    auto hz = [](double m) { return 700.0 * (pow(10.0, m / 2595.0) - 1.0); };
    double edge[kMel + 2], power[kFft / 2 + 1];
    for (int i = 0; i < kMel + 2; i++) edge[i] = hz(mel(20) + (mel(8000) - mel(20)) * i / (kMel + 1));
    for (int k = 0; k <= kFft / 2; k++) {
        double re = 0, im = 0;
        for (int n = 0; n < kWindow; n++) {
            double x = pcm[n] / 32768.0 * (0.5 - 0.5 * cos(2 * pi * n / kWindow));
            re += x * cos(2 * pi * k * n / kFft);
            im -= x * sin(2 * pi * k * n / kFft);
        }
        power[k] = re * re + im * im;
    }
    for (int m = 0; m < kMel; m++) {
        double e = 0;
        for (int k = 0; k <= kFft / 2; k++) {
            double f = 8000.0 * k / (kFft / 2);
            double w = fmin((f - edge[m]) / (edge[m + 1] - edge[m]), (edge[m + 2] - f) / (edge[m + 2] - edge[m + 1]));
            if (w > 0) e += power[k] * w;
        }
        out[m] = (float)log(fmax(e, 1e-10));
    }
}

static std::vector<int16_t> noise(int n, int amp, unsigned seed) {
    std::vector<int16_t> v(n);
    srand(seed);
    for (int i = 0; i < n; i++) v[i] = (int16_t)(rand() % (2 * amp + 1) - amp);
    return v;
}

static void test_mel() {
    mel_init();
    // 声に近い大きさの雑音と、1 kHz の音を足したもの
    std::vector<int16_t> pcm = noise(kRate, 3000, 1);
    for (int i = 0; i < kRate; i++) pcm[i] = (int16_t)(pcm[i] + 8000 * sin(2 * 3.14159265 * 1000 * i / kRate));
    int frames = (kRate - kWindow) / kHop + 1;
    std::vector<float> all(frames * kMel), db(frames), part(frames * kMel);
    Mel m;
    mel_reset(m);
    CHECK(mel_push(m, pcm.data(), kRate, all.data(), db.data(), frames) == frames);
    // 1) 定義どおりの計算と合う（フレームを飛び飛びに比べる）
    float worst = 0;
    for (int f = 0; f < frames; f += 13) {
        float want[kMel];
        slow_mel(pcm.data() + f * kHop, want);
        for (int i = 0; i < kMel; i++) worst = fmaxf(worst, fabsf(all[f * kMel + i] - want[i]));
    }
    printf("log-Mel の最大の差: %g\n", worst);
    CHECK(worst < 1e-3f);
    // 2) 少しずつ足しても、まとめて足したのと同じ
    mel_reset(m);
    int got = 0;
    for (int at = 0, step = 1; at < kRate; at += step, step = step * 7 % 523 + 1)
        got += mel_push(m, pcm.data() + at, step < kRate - at ? step : kRate - at, part.data() + got * kMel, nullptr, frames - got);
    CHECK(got == frames);
    CHECK(memcmp(all.data(), part.data(), all.size() * sizeof(float)) == 0);
    // 3) 窓がそろうまでは出さない。max を超えて書かない
    mel_reset(m);
    CHECK(mel_push(m, pcm.data(), kWindow - 1, all.data(), nullptr, frames) == 0);
    CHECK(mel_push(m, pcm.data(), 1 + 2 * kHop, all.data(), nullptr, 2) == 2);
    // 4) 音の大きさ: 振幅 8000 の正弦波は約 -18.2 dBFS、無音はとても小さい
    std::vector<int16_t> sine(kWindow), zero(kWindow);
    for (int i = 0; i < kWindow; i++) sine[i] = (int16_t)(8000 * sin(2 * 3.14159265 * 500 * i / kRate));
    float d;
    mel_reset(m);
    CHECK(mel_push(m, sine.data(), kWindow, all.data(), &d, 1) == 1);
    CHECK(fabsf(d - (float)(20 * log10(8000 / 32768.0 / sqrt(2.0)))) < 0.2f);
    mel_reset(m);
    CHECK(mel_push(m, zero.data(), kWindow, all.data(), &d, 1) == 1);
    CHECK(d < -90);
    CHECK(all[0] == logf(1e-10f));   // 無音の log-Mel は下限
}

static Ep run(Endpoint &e, float db, int n) {
    Ep r = EP_MORE;
    for (int i = 0; i < n && r == EP_MORE; i++) r = ep_step(e, db);
    return r;
}

static void test_endpoint() {
    Endpoint e;
    // 何も言わない: 5 秒で SILENT
    ep_reset(e);
    CHECK(run(e, -70, kWaitFrames - 1) == EP_MORE);
    CHECK(ep_step(e, -70) == EP_SILENT);
    // 話して、黙る: 静かになってから 0.8 秒で END
    ep_reset(e);
    CHECK(run(e, -70, 30) == EP_MORE);
    CHECK(run(e, -30, 100) == EP_MORE && e.spoke);
    CHECK(run(e, -70, kEndFrames - 1) == EP_MORE);
    CHECK(ep_step(e, -70) == EP_END);
    // 短い物音（タップの音など）は話し始めにならない
    ep_reset(e);
    CHECK(run(e, -70, 20) == EP_MORE);
    CHECK(run(e, -20, kOnsetFrames - 1) == EP_MORE && !e.spoke);
    CHECK(run(e, -70, kWaitFrames) == EP_SILENT);
    // 周りがうるさい（-40 dBFS）ときは、それより 10 dB 大きい声だけを数える
    ep_reset(e);
    CHECK(run(e, -40, 100) == EP_MORE && !e.spoke);
    CHECK(run(e, -35, 50) == EP_MORE && !e.spoke);
    CHECK(run(e, -25, 50) == EP_MORE && e.spoke);
    // 話し続けると 10 秒で打ち切る（END）
    ep_reset(e);
    CHECK(run(e, -70, 30) == EP_MORE);
    CHECK(run(e, -20, kMaxFrames - 31) == EP_MORE);
    CHECK(ep_step(e, -20) == EP_END);
    // マイクを始めた直後の無音（-100 dBFS より小さい）は、周りの音に数えない（実機では最初の数フレームが -120）
    ep_reset(e);
    CHECK(run(e, -120, 5) == EP_MORE);
    CHECK(run(e, -52, 50) == EP_MORE && !e.spoke);
    CHECK(run(e, -25, 50) == EP_MORE && e.spoke);
    CHECK(run(e, -52, kEndFrames) == EP_END);
    ep_reset(e);
    CHECK(run(e, -120, kWaitFrames) == EP_SILENT);   // ずっと無音でも、5 秒で終わる
    // 最初から大きい音が続くのは、周りの音とみなす（聞き始めの前に話していることはない）
    ep_reset(e);
    CHECK(run(e, -20, kWaitFrames) == EP_SILENT);
    // 話の途中の短い間（0.5 秒）では終わらない
    ep_reset(e);
    CHECK(run(e, -70, 20) == EP_MORE);
    CHECK(run(e, -20, 50) == EP_MORE);
    CHECK(run(e, -70, 50) == EP_MORE);
    CHECK(run(e, -20, 50) == EP_MORE);
    CHECK(run(e, -70, kEndFrames) == EP_END);
}

// 音量合わせ: 聞いたフレームの大きいほうから 5 % の大きさ（kLevelPercent）を目標（kTargetDb）にそろえる量を、log-Mel に足す値で返す
static void test_level() {
    const float ln10 = logf(10.0f);
    auto db = [&](float off) { return off * 10 / ln10; };
    Endpoint e;
    ep_reset(e);
    CHECK(fabsf(db(ep_offset(e)) - (kTargetDb - kQuietDb)) < 1e-3f);   // まだ何も聞いていないときは、静かな声とみなす
    run(e, -120, 10);   // 始めた直後の無音は数えない
    CHECK(fabsf(db(ep_offset(e)) - (kTargetDb - kQuietDb)) < 1e-3f);
    run(e, -70, 30);
    run(e, -45, 50);    // 声
    CHECK(fabsf(db(ep_offset(e)) - (kTargetDb + 45)) < 0.6f);
    run(e, -70, 400);   // 話の前後の静かな間が長くても、声が 5 % を超えていれば声に合わせる
    CHECK(fabsf(db(ep_offset(e)) - (kTargetDb + 45)) < 0.6f);
    ep_reset(e);
    run(e, -3, 50);     // 大きい声は下げる
    CHECK(fabsf(db(ep_offset(e)) - (kTargetDb + 3)) < 0.6f);
    ep_reset(e);
    run(e, 3, 50);      // 0 dBFS を超える（矩形波に近い）ものは 0 dBFS とみなす
    CHECK(fabsf(db(ep_offset(e)) - (kTargetDb - 0)) < 0.6f);
    ep_reset(e);
    run(e, -90, 50);    // 上げる量には上限がある
    CHECK(fabsf(db(ep_offset(e)) - kMaxBoostDb) < 1e-3f);
    // 足す値は、音を g 倍にしたのと同じ（log-Mel は 2 ln g ずれる）
    std::vector<int16_t> pcm = noise(kWindow, 2000, 3), big(kWindow);
    for (int i = 0; i < kWindow; i++) big[i] = (int16_t)(pcm[i] * 4);
    float a[kMel], b[kMel];
    Mel m;
    mel_reset(m);
    mel_push(m, pcm.data(), kWindow, a, nullptr, 1);
    mel_reset(m);
    mel_push(m, big.data(), kWindow, b, nullptr, 1);
    float worst = 0;
    for (int i = 0; i < kMel; i++) worst = fmaxf(worst, fabsf(b[i] - a[i] - 2 * logf(4)));
    CHECK(worst < 1e-3f);
}

static void test_ctc() {
    CHECK(strcmp(ctc_token(2), "あ") == 0);
    CHECK(strcmp(ctc_token(75), "きゃ") == 0);
    CHECK(strcmp(ctc_token(kTokens - 1), "ゔゅ") == 0);
    CHECK(strcmp(ctc_token(0), "") == 0 && strcmp(ctc_token(1), "") == 0 && strcmp(ctc_token(kTokens), "") == 0);
}

// 1 ステップの logit: 番号 id に確率 p を置き、残りは空白に寄せる
static std::vector<float> step(std::initializer_list<std::pair<int, float>> probs) {
    std::vector<float> lg(kTokens, -30.0f);
    float rest = 1;
    for (auto [id, p] : probs) lg[id] = logf(p), rest -= p;
    lg[0] = logf(rest > 1e-6f ? rest : 1e-6f);
    return lg;
}

static std::string decode(Beam &b, const std::vector<std::vector<float>> &steps, size_t cap = 64) {
    char out[64];
    beam_reset(b);
    for (auto &s : steps) beam_step(b, s.data());
    beam_text(b, out, cap);
    return out;
}

static Beam s_beam;   // 大きい（数十 KB）ので static

static void test_beam() {
    Beam &b = s_beam;
    auto id = [](const char *kana) { int i = 2; while (i < kTokens && strcmp(ctc_token(i), kana) != 0) i++; return i; };
    const int ka = id("か"), i = id("い"), su = id("す"), tsu = id("つ"), ta = id("た"), small_tsu = id("っ"), ku = id("く");
    // はっきりした音は貪欲法と同じ: か か（空白で区切る）不明 い
    CHECK(decode(b, {step({{ka, 0.9f}}), step({{ka, 0.9f}}), step({}), step({{ka, 0.9f}}), step({{1, 0.9f}}), step({{i, 0.9f}}), step({{i, 0.9f}})}) == "かかい");
    CHECK(decode(b, {step({}), step({})}) == "");
    // 「す」と「つ」が近いとき、ホットワードがなければ確率の高い「つ」、あれば「すたっく」
    std::vector<std::vector<float>> close = {step({{tsu, 0.6f}, {su, 0.3f}}), step({}), step({{ta, 0.9f}}), step({{small_tsu, 0.9f}}), step({{ku, 0.9f}})};
    CHECK(decode(b, close) == "つたっく");
    CHECK(beam_hotword(b, "すたっく"));
    CHECK(decode(b, close) == "すたっく");
    // 途中で外れれば得をしない（「すた」のあとが「っく」でない）
    CHECK(decode(b, {step({{tsu, 0.6f}, {su, 0.3f}}), step({}), step({{ta, 0.9f}}), step({{i, 0.9f}})}) == "つたい");
    CHECK(decode(b, close, 7) == "すた");   // 入らない字は足さない（1 字 3 バイト）
    // 読みの字に分けられないもの、長すぎるものは足さない
    CHECK(!beam_hotword(b, "abc"));
    CHECK(!beam_hotword(b, "あいうえおかきくけこさしすせそたち"));
}

// 字幕は原文の文ごと。読み上げも、原文を文で切ってから前処理する
static void test_caption() {
    auto sentence = [](const char *s) { return std::string(s, caption_sentence(s, strlen(s))); };
    CHECK(sentence("こんにちは。元気？") == "こんにちは。");
    CHECK(sentence("本当！？うん") == "本当！？");          // 続く区切りは同じ文に
    CHECK(sentence("「はい。」と言った") == "「はい。」");    // 閉じかっこも同じ文に
    CHECK(sentence("ok! next") == "ok!");
    CHECK(sentence("- 1 行目\n- 2 行目") == "- 1 行目\n");
    CHECK(sentence("区切りなし") == "区切りなし");
    size_t n = strlen("\n\u3000 あいう \n");
    const char *t = caption_trim("\n\u3000 あいう \n", &n);   // 前後の改行と空白（全角も）を削る
    CHECK(std::string(t, n) == "あいう");
    n = 3;
    caption_trim(" \n ", &n);
    CHECK(n == 0);

    // 文の音の始まりが 0、1000、3000 サンプル、合成したのは 5000 まで
    const CaptionMark m[] = {{0, "a", 1}, {1000, "b", 1}, {3000, "c", 1}};
    float f = -1;
    CHECK(caption_pick(m, 3, 3, 500, 0, 5000, &f) == 0 && fabsf(f - 0.5f) < 1e-6f);
    CHECK(caption_pick(m, 3, 3, 1000, 0, 5000, &f) == 1 && f == 0);
    CHECK(caption_pick(m, 3, 3, 4000, 0, 5000, &f) == 2 && fabsf(f - 0.5f) < 1e-6f);
    CHECK(caption_pick(m, 3, 3, 9000, 0, 5000, &f) == 2 && f == 1);   // 最後の文が鳴り終わっても残す
    CHECK(caption_pick(m, 0, 3, 500, 0, 5000, &f) < 0);                // 喋っていない
    // 文は先出しの分だけ早く替わる。どこまで来たか（frac）も先出しの分だけ進めるが、声がまだ文に入っていなければ 0
    CHECK(caption_pick(m, 3, 3, 800, 300, 5000, &f) == 1 && f == 0);
    CHECK(caption_pick(m, 3, 3, 500, 300, 5000, &f) == 0 && fabsf(f - 0.8f) < 1e-6f);
    CHECK(caption_pick(m, 1, 3, 0, 300, 100, &f) == 0 && f == 0);   // 最初の文を合成している間も 0（後ろの句を先に出さない）
    // 印は輪に置く（cap 個まで）。上書きされた古い文は選ばない
    const CaptionMark r[] = {{3000, "c", 1}, {1000, "b", 1}};   // 3 つ目（3000）が 0 番を上書きした
    CHECK(caption_pick(r, 3, 2, 1500, 0, 5000, &f) == 1);
    CHECK(caption_pick(r, 3, 2, 500, 0, 5000, &f) < 0);
    // スライドのページの切れ目（\f と資料の番号とページの 2 字）で文を切る。ページは押されて飛ぶので、印に書いてある
    const char *s = "\f3Aあ\f3Eい。\f4Bう\f3", *end = s + strlen(s);
    int deck = 0, page = 0;
    CHECK(caption_break(&s, end, &deck, &page) && deck == '3' && page == 1 && sentence(s) == "あ" && !caption_break(&s, end, &deck, &page));
    s += 3;
    CHECK(caption_break(&s, end, &deck, &page) && deck == '3' && page == 5 && sentence(s) == "い。");
    s += 6;
    CHECK(caption_break(&s, end, &deck, &page) && deck == '4' && page == 2);
    s += 3;
    CHECK(!caption_break(&s, end, &deck, &page) && sentence(s).size() == 2);   // ページのない印で止まらない
    // サンプルの位置は 32 bit で回る
    const CaptionMark w[] = {{0xFFFFFF00u, "x", 1}, {0x100u, "y", 1}};
    CHECK(caption_pick(w, 2, 2, 0u, 0, 0x300u, &f) == 0 && fabsf(f - 0.5f) < 1e-6f);
}

static void audio_test() {
    static AudioMemory mem;
    CHECK(sizeof mem == 1024 * 1024);
    CHECK(sizeof mem.input.ring == 4 * kRate * sizeof(int16_t));
    CHECK(sizeof mem.input.record == (kMaxFrames * kHop + 320) * sizeof(int16_t));
    AudioGate gate;
    for (int i = 0; i < 100; ++i) {
        CHECK(gate.take());
        gate.start();
        CHECK(gate.reading());
        gate.stop();
        gate.release();
        CHECK(!gate.idle() && !gate.take());   // 最後の読み取り中
        gate.drained();
        CHECK(gate.idle() && !gate.take());    // 送信用の録音がまだ要る
        gate.release();
        CHECK(gate.take() && !gate.take());    // 読み上げ中
        gate.release();
    }
}

int main() {
    audio_test();
    // 両機種のクラウド文字起こし。声の前後に 0.3 秒、録音範囲を超えたら切る。
    int from, to;
    CHECK(cloud_range(45, 200, 80, 200 * kHop, from, to) && from == 15 * kHop && to == 150 * kHop);
    CHECK(cloud_range(2, 1000, 0, 1000 * kHop, from, to) && from == 0 && to == 1000 * kHop);
    CHECK(!cloud_range(45, 200, 80, 0, from, to));   // 録音用の PSRAM がない
    CHECK(!cloud_range(-1, 500, 0, 500 * kHop, from, to));   // 発話なし
    test_caption();
    test_mel();
    test_endpoint();
    test_level();
    test_ctc();
    test_beam();
    printf(s_failed ? "listen_test: %d 件失敗\n" : "listen_test: ok\n", s_failed);
    return s_failed ? 1 : 0;
}
