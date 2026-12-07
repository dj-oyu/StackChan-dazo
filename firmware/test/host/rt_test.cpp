// Realtime の声の会話の、ESP-IDF に依存しない部分（next/main/voice/rt.cpp）と、I2S0 の音の形（next/main/devices/pcm.cpp）のテスト:
// G.711（μ-law・A-law）の符号化と復号、16 kHz → 8 kHz、base64、WebSocket のフレームと手始めの要求、メッセージの組み立てと読み取り
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include "devices/pcm.h"
#include "jscan.h"
#include "voice/rt.h"

static int s_failed;
#define CHECK(c) \
    do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); s_failed++; } } while (0)

static void g711() {
    // ITU-T G.711 の表の値（16 bit に広げたもの）
    CHECK(rt_ulaw(0) == 0xFF);
    CHECK(rt_unulaw(0xFF) == 0 && rt_unulaw(0x7F) == 0);
    CHECK(rt_unulaw(0x80) == 32124 && rt_unulaw(0x00) == -32124);
    CHECK(rt_alaw(0) == 0xD5);
    CHECK(rt_unalaw(0xD5) == 8 && rt_unalaw(0x55) == -8);
    CHECK(rt_unalaw(0xAA) == 32256 && rt_unalaw(0x2A) == -32256);
    // 端も含めて、どの値も 1 つの符号に決まり、戻すと量子化の幅の半分くらいに収まる
    int worst_u = 0, worst_a = 0;
    for (int x = -32768; x <= 32767; x++) {
        int du = abs(rt_unulaw(rt_ulaw((int16_t)x)) - x), da = abs(rt_unalaw(rt_alaw((int16_t)x)) - x);
        if (abs(x) <= 32000) {
            if (du > abs(x) / 16 + 8) worst_u = x;
            if (da > abs(x) / 16 + 16) worst_a = x;
        }
    }
    CHECK(worst_u == 0);
    CHECK(worst_a == 0);
    // 符号 → 値 → 符号は元に戻る（全 256 個）
    bool back = true;
    for (int c = 0; c < 256; c++) {
        back &= rt_alaw(rt_unalaw((uint8_t)c)) == c;
        if (c != 0x7F) back &= rt_ulaw(rt_unulaw((uint8_t)c)) == c;   // μ-law の 0x7F（-0）は 0xFF（+0）になる
    }
    CHECK(back);
    // 大きい値の向きが合っている（単調）
    bool mono = true;
    for (int x = -32000; x < 32000; x += 7) mono &= rt_unulaw(rt_ulaw((int16_t)x)) <= rt_unulaw(rt_ulaw((int16_t)(x + 7)));
    CHECK(mono);
}

// 16 kHz の正弦波を 8 kHz にして、後半の振幅を測る
static double amp_after_down(double hz, double a) {
    RtDown d;
    rt_down_reset(d);
    static int16_t in[3200], out[1600];
    for (int i = 0; i < 3200; i++) in[i] = (int16_t)lround(a * sin(2 * 3.14159265358979 * hz * i / 16000));
    int got = 0;
    for (int at = 0; at < 3200; at += 320) got += rt_down(d, in + at, 320, out + got);   // 20 ms ずつ
    CHECK(got == 1600);
    double peak = 0;
    for (int i = 800; i < 1600; i++) peak = fmax(peak, fabs((double)out[i]));
    return peak / a;
}

static void down() {
    CHECK(fabs(amp_after_down(300, 10000) - 1) < 0.05);
    CHECK(fabs(amp_after_down(1000, 10000) - 1) < 0.05);
    CHECK(fabs(amp_after_down(2500, 10000) - 1) < 0.08);
    CHECK(amp_after_down(5000, 10000) < 0.02);   // 8 kHz では 3 kHz に折り返して聞こえるので、消す
    CHECK(amp_after_down(7000, 10000) < 0.02);
    // 直流がそのまま通り、大きな音で溢れない
    RtDown d;
    rt_down_reset(d);
    int16_t in[320], out[160];
    for (int i = 0; i < 320; i++) in[i] = 32767;
    rt_down(d, in, 320, out);
    rt_down(d, in, 320, out);
    CHECK(out[159] >= 32700);
    for (int i = 0; i < 320; i++) in[i] = (int16_t)(i % 2 ? 32767 : -32768);
    for (int k = 0; k < 3; k++) rt_down(d, in, 320, out);
    bool sane = true;
    for (int i = 0; i < 160; i++) sane &= abs(out[i]) < 2000;   // 8 kHz の最高音は消える
    CHECK(sane);
}

static void base64() {
    char s[64];
    CHECK(rt_b64((const uint8_t *)"", 0, s) == 0);
    CHECK(rt_b64((const uint8_t *)"f", 1, s) == 4 && memcmp(s, "Zg==", 4) == 0);
    CHECK(rt_b64((const uint8_t *)"fo", 2, s) == 4 && memcmp(s, "Zm8=", 4) == 0);
    CHECK(rt_b64((const uint8_t *)"foobar", 6, s) == 8 && memcmp(s, "Zm9vYmFy", 8) == 0);
    uint8_t b[64];
    CHECK(rt_unb64("Zm9vYmE=", 8, b, sizeof b) == 5 && memcmp(b, "fooba", 5) == 0);
    CHECK(rt_unb64("Zm8=", 4, b, sizeof b) == 2 && memcmp(b, "fo", 2) == 0);
    CHECK(rt_unb64("", 0, b, sizeof b) == 0);
    CHECK(rt_unb64("Zm9v!mE=", 8, b, sizeof b) == -1);   // 知らない字
    CHECK(rt_unb64("Zm9vYmE", 7, b, sizeof b) == -1);    // 4 の倍数でない
    CHECK(rt_unb64("Zm9vYmFy", 8, b, 5) == -1);          // 入りきらない
    // 全部のバイトが行き来できる
    uint8_t all[256], back[256];
    char enc[344];
    for (int i = 0; i < 256; i++) all[i] = (uint8_t)i;
    size_t n = rt_b64(all, 256, enc);
    CHECK(n == 344 && rt_unb64(enc, n, back, sizeof back) == 256 && memcmp(all, back, 256) == 0);
}

static void ws() {
    // 本体から送るフレームは、かならずマスクする（RFC 6455 5.3）
    uint8_t h[14];
    size_t n = rt_ws_head(h, RT_WS_TEXT, 5, 0x37fa213d);
    CHECK(n == 6 && h[0] == 0x81 && h[1] == 0x85 && h[2] == 0x37 && h[3] == 0xfa && h[4] == 0x21 && h[5] == 0x3d);
    uint8_t p[] = {'H', 'e', 'l', 'l', 'o'};
    rt_ws_mask(p, 5, 0x37fa213d);
    const uint8_t want[] = {0x7f, 0x9f, 0x4d, 0x51, 0x58};   // RFC 6455 5.7 の例
    CHECK(memcmp(p, want, 5) == 0);
    n = rt_ws_head(h, RT_WS_TEXT, 300, 1);
    CHECK(n == 8 && h[1] == (0x80 | 126) && h[2] == 1 && h[3] == 44);
    n = rt_ws_head(h, RT_WS_PONG, 70000, 1);
    CHECK(n == 14 && h[0] == 0x8A && h[1] == (0x80 | 127) && h[7] == 0x01 && h[8] == 0x11 && h[9] == 0x70);

    // サーバーからのフレームを読む（マスクなし）
    RtFrame f;
    const uint8_t hello[] = {0x81, 0x05, 'H', 'e', 'l', 'l', 'o'};
    CHECK(rt_ws_parse(hello, 7, 1 << 20, &f) == 1 && f.op == RT_WS_TEXT && f.fin && f.head == 2 && f.len == 5);
    CHECK(rt_ws_parse(hello, 6, 1 << 20, &f) == 0);   // 中身がまだそろわない
    CHECK(rt_ws_parse(hello, 1, 1 << 20, &f) == 0);   // 頭もそろわない
    const uint8_t frag[] = {0x01, 0x03, 'H', 'e', 'l'};   // 続きがあるテキスト
    CHECK(rt_ws_parse(frag, 5, 1 << 20, &f) == 1 && f.op == RT_WS_TEXT && !f.fin);
    uint8_t big[4 + 300] = {0x81, 126, 1, 44};
    CHECK(rt_ws_parse(big, sizeof big, 1 << 20, &f) == 1 && f.head == 4 && f.len == 300);
    CHECK(rt_ws_parse(big, sizeof big, 200, &f) == -1);   // 入れ物より大きい
    uint8_t huge[10] = {0x81, 127, 0, 0, 0, 1, 0, 0, 0, 0};
    CHECK(rt_ws_parse(huge, 10, 1 << 20, &f) == -1);
    const uint8_t masked[] = {0x81, 0x85, 1, 2, 3, 4, 0, 0, 0, 0, 0};   // サーバーはマスクしない
    CHECK(rt_ws_parse(masked, sizeof masked, 1 << 20, &f) == -1);
    const uint8_t ping[] = {0x89, 0x00};
    CHECK(rt_ws_parse(ping, 2, 1 << 20, &f) == 1 && f.op == RT_WS_PING && f.len == 0);

    // 手始めの要求と、受け入れの返事
    char req[512];
    int r = rt_ws_request(req, sizeof req, "api.openai.com", "/v1/realtime?model=m", "dGhlIHNhbXBsZSBub25jZQ==", "sk-x");
    std::string s(req, r > 0 ? r : 0);
    CHECK(r > 0 && s.rfind("GET /v1/realtime?model=m HTTP/1.1\r\n", 0) == 0);
    CHECK(s.find("\r\nHost: api.openai.com\r\n") != std::string::npos && s.find("\r\nUpgrade: websocket\r\n") != std::string::npos);
    CHECK(s.find("\r\nConnection: Upgrade\r\n") != std::string::npos && s.find("\r\nSec-WebSocket-Version: 13\r\n") != std::string::npos);
    CHECK(s.find("\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n") != std::string::npos);
    CHECK(s.find("\r\nAuthorization: Bearer sk-x\r\n") != std::string::npos && s.size() >= 4 && s.substr(s.size() - 4) == "\r\n\r\n");
    CHECK(rt_ws_request(req, 40, "api.openai.com", "/v1/realtime", "k", "sk-x") < 0);   // 入りきらない
    CHECK(rt_ws_accepted("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n\r\n"));
    CHECK(!rt_ws_accepted("HTTP/1.1 401 Unauthorized\r\n\r\n"));
    int body = rt_ws_head_end("HTTP/1.1 101 OK\r\nA: b\r\n\r\n\x81\x00", 27);
    CHECK(body == 25);
    CHECK(rt_ws_head_end("HTTP/1.1 101 OK\r\nA: b\r\n", 23) < 0);
}

static void messages() {
    static char buf[4096];
    // session.update: G.711 の入出力、サーバー側のターンの検出、声、指示
    int32_t n = rt_session(buf, sizeof buf, "短く話す。\"引用\"も", "marin");
    CHECK(n > 0);
    js_val root = js_parse(buf, (size_t)n);
    CHECK(js_str_eq(js_get(root, "type"), "session.update"));
    js_val ses = js_get(root, "session");
    CHECK(js_str_eq(js_get(ses, "type"), "realtime"));
    CHECK(js_str_eq(js_at(js_get(ses, "output_modalities"), 0), "audio") && js_count(js_get(ses, "output_modalities")) == 1);
    char ins[64];
    CHECK(js_str(js_get(ses, "instructions"), ins, sizeof ins) > 0 && strcmp(ins, "短く話す。\"引用\"も") == 0);
    js_val in = js_get(js_get(ses, "audio"), "input"), out = js_get(js_get(ses, "audio"), "output");
    CHECK(js_str_eq(js_get(js_get(in, "format"), "type"), "audio/pcmu"));
    CHECK(js_str_eq(js_get(js_get(out, "format"), "type"), "audio/pcmu"));
    CHECK(js_str_eq(js_get(out, "voice"), "marin"));
    js_val td = js_get(in, "turn_detection");
    CHECK(js_str_eq(js_get(td, "type"), "server_vad"));
    CHECK(js_is_true(js_get(td, "create_response")));
    int64_t ms = 0;
    CHECK(js_int(js_get(td, "silence_duration_ms"), &ms) && ms > 0);
    // 喋りながら聞く（エコーは AEC で消す）。話しかけられたら、サーバーが返事を取り消す。
    // 消し残りの余韻や物音で話し始めとみなさないよう、しきい値は既定（0.5）より高くする
    CHECK(js_is_true(js_get(td, "interrupt_response")));
    js_val th = js_get(td, "threshold");
    CHECK(js_type(th) == JS_NUM && th.n == 3 && memcmp(th.p, "0.5", 3) == 0);
    CHECK(rt_session(buf, 64, "x", "marin") < 0);

    // 音を足す: base64 にして 1 つのメッセージ
    const uint8_t pcmu[] = {0xff, 0x00, 0x7f, 0x80};
    n = rt_append(buf, sizeof buf, pcmu, sizeof pcmu);
    CHECK(n > 0 && strcmp(buf, "{\"type\":\"input_audio_buffer.append\",\"audio\":\"/wB/gA==\"}") == 0);
    root = js_parse(buf, (size_t)n);
    CHECK(js_str_eq(js_get(root, "type"), "input_audio_buffer.append"));
    CHECK(rt_append(buf, 40, pcmu, sizeof pcmu) < 0);
    CHECK(rt_append_cap(800) >= (size_t)rt_append(buf, sizeof buf, (const uint8_t *)buf, 0) + 1068);   // 100 ms の音が入る大きさ
    // 半二重（spec の talkSendsMic）: 返事の途中と、鳴らし終えて響きが残るあいだは、マイクの音を送らない
    CHECK(!rt_sends_mic(true, 10 * 1000 * 1000));
    CHECK(!rt_sends_mic(false, 0) && !rt_sends_mic(false, kRtEchoTailUs - 1));
    CHECK(rt_sends_mic(false, kRtEchoTailUs) && rt_sends_mic(false, 10 * 1000 * 1000));
    n = rt_cancel(buf, sizeof buf);
    CHECK(n > 0 && strcmp(buf, "{\"type\":\"response.cancel\"}") == 0);

    // サーバーからのメッセージを読む
    RtMsg m;
    auto read = [&](const char *json) {
        static char b[512];
        size_t len = strlen(json);
        memcpy(b, json, len + 1);
        return rt_read(b, len, &m);
    };
    CHECK(read("{\"type\":\"session.updated\",\"session\":{\"type\":\"realtime\"}}") == RT_M_SESSION);
    CHECK(read("{\"type\":\"session.created\",\"event_id\":\"e1\"}") == RT_M_OTHER);
    CHECK(read("{\"type\":\"input_audio_buffer.speech_started\",\"audio_start_ms\":100}") == RT_M_SPEECH);
    CHECK(read("{\"type\":\"response.created\",\"response\":{\"id\":\"r1\"}}") == RT_M_RESPONSE);
    CHECK(read("{\"type\":\"response.output_audio.delta\",\"response_id\":\"r1\",\"delta\":\"/wB/gA==\"}") == RT_M_AUDIO);
    CHECK(m.n == 8 && memcmp(m.s, "/wB/gA==", 8) == 0);
    CHECK(read("{\"type\":\"response.output_audio_transcript.done\",\"transcript\":\"こんにちは\"}") == RT_M_TEXT);
    CHECK(m.n == strlen("こんにちは") && memcmp(m.s, "こんにちは", m.n) == 0);
    CHECK(read("{\"type\":\"response.done\",\"response\":{\"status\":\"completed\"}}") == RT_M_DONE);
    CHECK(read("{\"type\":\"error\",\"error\":{\"type\":\"invalid_request_error\",\"message\":\"bad key\"}}") == RT_M_ERROR);
    CHECK(m.n == 7 && memcmp(m.s, "bad key", 7) == 0);
    CHECK(read("{\"type\":\"rate_limits.updated\"}") == RT_M_OTHER);
    CHECK(read("not json") == RT_M_OTHER);
    CHECK(read("{\"type\":\"response.output_audio.delta\"}") == RT_M_OTHER);   // 音がない
}

// 25 kHz の正弦波を 16 kHz にして、後半の振幅を測る
static double amp_after_down25(double hz, double a) {
    PcmDown25 d;
    pcm_down25_reset(d);
    static int16_t in[25000], out[16001];
    for (int i = 0; i < 25000; i++) in[i] = (int16_t)lround(a * sin(2 * 3.14159265358979 * hz * i / 25000));
    int got = 0;
    for (int at = 0; at < 25000; at += 250) got += pcm_down25(d, in + at, 250, out + got);   // 10 ms ずつ
    CHECK(abs(got - 16000) <= 1);
    double peak = 0;
    for (int i = 8000; i < got; i++) peak = fmax(peak, fabs((double)out[i]));
    return peak / a;
}

static void pcm() {
    CHECK(fabs(amp_after_down25(300, 10000) - 1) < 0.03);
    CHECK(fabs(amp_after_down25(1000, 10000) - 1) < 0.03);
    CHECK(fabs(amp_after_down25(3500, 10000) - 1) < 0.1);
    CHECK(amp_after_down25(11000, 10000) < 0.02);   // 16 kHz では 5 kHz に折り返して聞こえるので、消す
    CHECK(amp_after_down25(12000, 10000) < 0.02);
    PcmDown25 d;   // 直流はそのまま通る
    pcm_down25_reset(d);
    static int16_t in[2500], out[1601];
    for (int i = 0; i < 2500; i++) in[i] = 10000;
    int n = pcm_down25(d, in, 2500, out);
    CHECK(n >= 1599 && n <= 1601 && abs(out[n - 1] - 10000) < 30);
    // エコーキャンセルの参照: スピーカーに送った音を、マイクの 1 フレームごとに 1 つ出す。空なら 0（線に流れているのも無音）
    static PcmRef r;
    pcm_ref_reset(r);
    CHECK(pcm_ref_pop(r) == 0);
    const int16_t a[3] = {5, -6, 7};
    pcm_ref_push(r, a, 3);
    CHECK(pcm_ref_pop(r) == 5 && pcm_ref_pop(r) == -6 && pcm_ref_pop(r) == 7 && pcm_ref_pop(r) == 0);
    static int16_t many[kPcmRef + 10];
    for (uint32_t i = 0; i < kPcmRef + 10; i++) many[i] = (int16_t)(i % 1000 + 1);
    pcm_ref_push(r, many, kPcmRef + 10);   // 入りきらない新しい分は捨てる（古い分を動かすのは読む側だけ）
    int got = 0;
    while (pcm_ref_pop(r) != 0) got++;
    CHECK(got == (int)kPcmRef);
    pcm_ref_push(r, a, 3);
    pcm_ref_reset(r);   // マイクを始め直したら、前の分は使わない
    CHECK(pcm_ref_pop(r) == 0);
}

int main() {
    pcm();
    g711();
    down();
    base64();
    ws();
    messages();
    if (s_failed) { printf("%d failed\n", s_failed); return 1; }
    printf("rt: ok\n");
    return 0;
}
