// 文字起こし（Ralomi）の前後の処理。ESP-IDF に依存しない（PC のテスト test/host/listen_test.cpp で試す）。
//   マイクの音（16 kHz）→ log-Mel（40 個 / 10 ms）→ 話し終わりの検出 → モデル（voice/stt.cpp）→ CTC の読み出し → かな
// log-Mel は配布元の features.py と同じ: 400 サンプルの Hann 窓、160 サンプルずつずらす、512 点 FFT のパワー、
// HTK の三角フィルター（20 Hz〜8 kHz）、自然対数（1e-10 で下を切る）。正規化はしない
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace listen {

constexpr int kRate = 16000, kWindow = 400, kHop = 160, kFft = 512, kMel = 40;

void mel_init();   // 窓とフィルターの表を作る（1 回だけ）

// マイクの音を少しずつ足し、そろったフレームの log-Mel を out（kMel 個ずつ）に書く。
// db があれば、フレームの音の大きさ（窓の中の平均パワー、dBFS）も書く。返すのは書いたフレームの数（max まで）
struct Mel {
    float buf[kWindow];
    int have;   // buf にたまったサンプルの数
};
void mel_reset(Mel &m);
int mel_push(Mel &m, const int16_t *pcm, int n, float *out, float *db, int max);

// 話し終わりの検出。フレーム（10 ms）ごとの音の大きさを渡す。時間はフレームの数で決める
constexpr int kOnsetFrames = 5;      // 声が 50 ms 続いたら、話し始めた
constexpr int kEndFrames = 80;       // 話し始めたあと、0.8 秒静かなら話し終わった
constexpr int kWaitFrames = 500;     // 5 秒たっても話し始めなければ、何も言わなかった
constexpr int kMaxFrames = 1000;     // 10 秒で打ち切る
constexpr float kMarginDb = 10, kFloorDb = -55;   // 声とみなすのは、周りの音より 10 dB 大きく、-55 dBFS より大きいとき
constexpr float kSilentDb = -100;                 // これより小さいのはマイクを始めた直後の無音。周りの音に数えない
enum Ep { EP_MORE, EP_END, EP_SILENT };   // まだ聞く / 話し終わった（打ち切りも）/ 何も言わなかった
// 送信する声の前後に 0.3 秒ずつ付け、録れたサンプルの範囲に収める。
inline bool cloud_range(int onset, int frames, int quiet, int recorded, int &from, int &to) {
    from = onset > 30 ? (onset - 30) * kHop : 0;
    to = (frames - quiet + 30) * kHop;
    if (to > recorded) to = recorded;
    return onset >= 0 && to > from;
}
struct Endpoint {
    int frames, loud, quiet;   // 聞いたフレーム、続いている大きいフレーム、話し始めてから続いている静かなフレーム
    bool spoke, known;         // 話し始めた、周りの音の大きさが分かった
    float floor;               // 周りの音の大きさ（dBFS）
    unsigned short hist[100];  // 音の大きさ（-100〜0 dBFS、1 dB ずつ）ごとのフレームの数（音量合わせに使う）
};
void ep_reset(Endpoint &e);
Ep ep_step(Endpoint &e, float db);

// 音量合わせ。モデルは log-Mel を正規化しないので、音の大きさで結果が変わる（PC で 10 dB ずれると崩れ始めた）。
// 聞いたフレームの大きいほうから kLevelPercent % の大きさが kTargetDb になるよう、log-Mel に足す値（音を g 倍 → 2 ln g）を返す。
// 何も聞いていなければ kQuietDb とみなす。値は PC で、TTS の音と実機で録った 2 つの音がそろって読めるところから選んだ
constexpr float kTargetDb = -19, kQuietDb = -40, kMaxBoostDb = 35;
constexpr int kLevelPercent = 5;
float ep_offset(const Endpoint &e);

// CTC の読み出し（0 は空白、1 は不明。同じ番号が続けば 1 字、空白で区切る）。ビーム探索で、ホットワード（名前など）の読みには
// 1 字ごとに kHotBonus を足して選びやすくする。最後まで合わなければ足した分は戻す。PC（FP32）で、実機の録音と TTS に部屋の
// 雑音を混ぜた音では、貪欲法で「すたっくちゃん」が 17 回中 0 回だったのが 16 回になり、似た音の 30 文では一度も出ず、
// かなの誤りは 32% から 22% に減った（足す値 2.5 から、似た語を寄せ始めた）
constexpr int kTokens = 157;
constexpr int kBeam = 8, kBeamTop = 8, kBeamLen = 160, kHotWords = 4, kHotLen = 16;
constexpr float kHotBonus = 2.0f;
const char *ctc_token(int id);
struct Hyp {
    uint8_t tok[kBeamLen];
    uint8_t len, word, pos;   // 合わせているホットワード（kHotWords なら無し）と、合った字の数
    float pb, pnb;            // 空白で終わる・字で終わる道の対数確率
    float done, part;         // 合い終わったホットワードの得点、合わせている途中の得点
};
struct Beam {
    Hyp hyp[kBeam], next[kBeam * (kBeamTop + 1)];
    int n;
    uint8_t hot[kHotWords][kHotLen], hot_len[kHotWords];
    int hots;
};
void beam_reset(Beam &b);                       // 聞き始めに。ホットワードは残す
bool beam_hotword(Beam &b, const char *kana);   // ホットワードを足す（読みの字に分けられないか、入らなければ false）
void beam_step(Beam &b, const float *logit);    // 1 ステップ（kTokens 個の logit）を読む
void beam_text(const Beam &b, char *out, size_t cap);   // いちばんよい読み。入らない字は足さない

}  // namespace listen
