// Realtime の声の会話（OpenAI Realtime API、WebSocket）の、ESP-IDF に依存しない部分。PC のテスト test/host/rt_test.cpp で試す。
//   マイク（16 kHz）→ rt_down で 8 kHz → G.711 μ-law → base64 → input_audio_buffer.append
//   response.output_audio.delta → base64 を戻す → μ-law を戻す（8 kHz）→ スピーカー（devices_play が 25 kHz に直す）
// 音の形式は session.update で決める（audio/pcmu。8 kHz・1 サンプル 1 バイト）。つなぎ方は voice/realtime.cpp
#pragma once
#include <stddef.h>
#include <stdint.h>

// G.711（ITU-T）。16 bit の値と 8 bit の符号の行き来
uint8_t rt_ulaw(int16_t x);
int16_t rt_unulaw(uint8_t u);
uint8_t rt_alaw(int16_t x);
int16_t rt_unalaw(uint8_t a);

// 16 kHz → 8 kHz。3.5 kHz より上を FIR（23 タップ）で消してから 1 つおきに取る。n は偶数で、n / 2 個を out に書いて返す
constexpr int kRtTaps = 23;
struct RtDown { int16_t h[kRtTaps - 1]; };   // 前の呼び出しの終わりのサンプル
void rt_down_reset(RtDown &d);
int rt_down(RtDown &d, const int16_t *in, int n, int16_t *out);

// base64（RFC 4648、= で埋める）。rt_b64 は 4 * ceil(n / 3) 字を書いて返す（NUL は足さない）。
// rt_unb64 は書いたバイト数。字が正しくないか cap に入らなければ -1
size_t rt_b64(const uint8_t *in, size_t n, char *out);
int rt_unb64(const char *in, size_t n, uint8_t *out, size_t cap);

// WebSocket（RFC 6455）
enum { RT_WS_CONT = 0, RT_WS_TEXT = 1, RT_WS_CLOSE = 8, RT_WS_PING = 9, RT_WS_PONG = 10 };
// 本体から送るフレームの頭（FIN つき、マスクの鍵まで）を out（14 バイト）に書いて、その長さを返す
size_t rt_ws_head(uint8_t *out, int op, size_t len, uint32_t mask);
void rt_ws_mask(uint8_t *p, size_t n, uint32_t mask);   // 中身を鍵で xor する（先頭から）
// サーバーからのフレームを buf[0..n) の先頭から読む。頭と中身がそろったら 1、まだなら 0、
// マスクされている・max より大きいなら -1（つなぎ直す）
struct RtFrame { int op; bool fin; size_t head, len; };
int rt_ws_parse(const uint8_t *buf, size_t n, size_t max, RtFrame *f);
// 手始めの HTTP の要求。長さを返す（入らなければ -1）
int rt_ws_request(char *out, size_t cap, const char *host, const char *path, const char *key, const char *api_key);
bool rt_ws_accepted(const char *resp);   // 101 で受け入れられた
int rt_ws_head_end(const char *buf, size_t n);   // 返事の頭の終わり（空行の次）の位置。まだなければ -1

// 送るメッセージ（JSON）。長さを返す（入らなければ -1）。out は NUL で終わる
int32_t rt_session(char *out, size_t cap, const char *instructions, const char *voice);
int32_t rt_append(char *out, size_t cap, const uint8_t *g711, size_t n);
size_t rt_append_cap(size_t n);   // n バイトの音の rt_append に要る大きさ（NUL も入れて）
int32_t rt_cancel(char *out, size_t cap);   // response.cancel（タッチで黙らせた）

// 半二重（仕様には書かない。ここだけの決まり）: 返事の途中と、鳴らし終えて quiet_us がこれに届くまで（DMA の残りと部屋の響き）は、マイクを起動しない
static constexpr int64_t kRtEchoTailUs = 400 * 1000;
inline bool rt_mic_allowed(bool ready, bool replying, bool drained, int64_t quiet_us) {
    return ready && !replying && drained && quiet_us >= kRtEchoTailUs;
}

// 受けたメッセージ。buf は jscan の置き場の決まり（16 バイトの切り上げまで読める）を守る
enum RtKind {
    RT_M_OTHER,      // 使わないもの・読めないもの
    RT_M_SESSION,    // session.updated（設定が通った）
    RT_M_SPEECH,     // input_audio_buffer.speech_started（話し始めた）
    RT_M_RESPONSE,   // response.created（返事を作り始めた）
    RT_M_AUDIO,      // response.output_audio.delta（s は base64 の音）
    RT_M_TEXT,       // response.output_audio_transcript.done（s は返事の文）
    RT_M_DONE,       // response.done
    RT_M_ERROR,      // error（s は説明）
};
struct RtMsg { const char *s; size_t n; };   // 中身は buf の中を指す（エスケープがあれば写さないので、そのまま）
RtKind rt_read(const char *buf, size_t n, RtMsg *m);
