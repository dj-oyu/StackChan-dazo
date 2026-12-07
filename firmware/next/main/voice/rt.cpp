// Realtime の声の会話の、ESP-IDF に依存しない部分（rt.h）
#include "voice/rt.h"
#include <stdio.h>
#include <string.h>
#include "jscan.h"

// ---------- G.711（Sun の g711.c と同じ計算） ----------
uint8_t rt_ulaw(int16_t x) {
    int v = x, sign = 0;
    if (v < 0) v = -v, sign = 0x80;
    if (v > 32635) v = 32635;
    v += 0x84;
    int exp = 7;
    for (int mask = 0x4000; !(v & mask) && exp > 0; mask >>= 1) exp--;
    return (uint8_t)~(sign | exp << 4 | ((v >> (exp + 3)) & 0x0F));
}

int16_t rt_unulaw(uint8_t u) {
    u = (uint8_t)~u;
    int x = ((((u & 0x0F) << 3) + 0x84) << ((u >> 4) & 7)) - 0x84;
    return (int16_t)(u & 0x80 ? -x : x);
}

uint8_t rt_alaw(int16_t x) {
    int v = x >> 3, mask = 0xD5;   // 13 bit
    if (v < 0) v = -v - 1, mask = 0x55;
    int seg = 0;
    while (seg < 8 && v > (0x20 << seg) - 1) seg++;
    if (seg >= 8) return (uint8_t)(0x7F ^ mask);
    return (uint8_t)((seg << 4 | ((v >> (seg < 2 ? 1 : seg)) & 0x0F)) ^ mask);
}

int16_t rt_unalaw(uint8_t a) {
    a ^= 0x55;
    int t = (a & 0x0F) << 4, seg = (a & 0x70) >> 4;
    if (seg == 0) t += 8;
    else t = (t + 0x108) << (seg - 1);
    return (int16_t)(a & 0x80 ? t : -t);
}

// ---------- 16 kHz → 8 kHz ----------
// 窓つき sinc（ハミング窓、3.5 kHz で切る）。合計は 32768（直流をそのまま通す）
static const int16_t kTap[kRtTaps] = {42, 95, -34, -310, -101, 760, 700, -1344, -2425, 1845, 10011, 14290,
                                      10011, 1845, -2425, -1344, 700, 760, -101, -310, -34, 95, 42};

void rt_down_reset(RtDown &d) { memset(d.h, 0, sizeof d.h); }

int rt_down(RtDown &d, const int16_t *in, int n, int16_t *out) {
    constexpr int kHist = kRtTaps - 1, kPart = 320;
    int16_t x[kHist + kPart];
    int made = 0;
    for (int at = 0; at < n; at += kPart) {
        int m = n - at < kPart ? n - at : kPart;
        memcpy(x, d.h, sizeof d.h);
        memcpy(x + kHist, in + at, m * sizeof *in);
        for (int k = 1; k < m; k += 2) {   // 入力の奇数番目で 1 つ出す（2 つに 1 つ）
            int32_t acc = 1 << 14;
            for (int j = 0; j < kRtTaps; j++) acc += (int32_t)kTap[j] * x[k + j];
            acc >>= 15;
            out[made++] = (int16_t)(acc > 32767 ? 32767 : acc < -32768 ? -32768 : acc);
        }
        memcpy(d.h, x + m, sizeof d.h);
    }
    return made;
}

// ---------- base64 ----------
static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

size_t rt_b64(const uint8_t *in, size_t n, char *out) {
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = kB64[v >> 18];
        out[o++] = kB64[(v >> 12) & 63];
        out[o++] = i + 1 < n ? kB64[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < n ? kB64[v & 63] : '=';
    }
    return o;
}

static int b64_value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '+' ? 62 : c == '/' ? 63 : -1;
}

int rt_unb64(const char *in, size_t n, uint8_t *out, size_t cap) {
    if (n % 4) return -1;
    size_t o = 0;
    for (size_t i = 0; i < n; i += 4) {
        int pad = (in[i + 3] == '=') + (in[i + 2] == '=' && in[i + 3] == '=');
        if (pad && i + 4 != n) return -1;
        uint32_t v = 0;
        for (int j = 0; j < 4; j++) {
            int c = j >= 4 - pad ? 0 : b64_value(in[i + j]);
            if (c < 0) return -1;
            v = v << 6 | (uint32_t)c;
        }
        if (o + 3 - pad > cap) return -1;
        out[o++] = (uint8_t)(v >> 16);
        if (pad < 2) out[o++] = (uint8_t)(v >> 8);
        if (pad < 1) out[o++] = (uint8_t)v;
    }
    return (int)o;
}

// ---------- WebSocket ----------
size_t rt_ws_head(uint8_t *out, int op, size_t len, uint32_t mask) {
    size_t h = 0;
    out[h++] = (uint8_t)(0x80 | op);
    if (len < 126) {
        out[h++] = (uint8_t)(0x80 | len);
    } else if (len <= 0xFFFF) {
        out[h++] = 0x80 | 126;
        out[h++] = (uint8_t)(len >> 8), out[h++] = (uint8_t)len;
    } else {
        out[h++] = 0x80 | 127;
        for (int s = 56; s >= 0; s -= 8) out[h++] = (uint8_t)((uint64_t)len >> s);
    }
    for (int s = 24; s >= 0; s -= 8) out[h++] = (uint8_t)(mask >> s);
    return h;
}

void rt_ws_mask(uint8_t *p, size_t n, uint32_t mask) {
    for (size_t i = 0; i < n; i++) p[i] ^= (uint8_t)(mask >> (24 - 8 * (i & 3)));
}

int rt_ws_parse(const uint8_t *buf, size_t n, size_t max, RtFrame *f) {
    if (n < 2) return 0;
    if (buf[1] & 0x80) return -1;
    f->fin = buf[0] & 0x80;
    f->op = buf[0] & 0x0F;
    uint64_t len = buf[1] & 0x7F;
    size_t head = 2;
    if (len >= 126) {
        size_t k = len == 126 ? 2 : 8;
        if (n < 2 + k) return 0;
        len = 0;
        for (size_t i = 0; i < k; i++) len = len << 8 | buf[2 + i];
        head += k;
    }
    if (len > max) return -1;
    f->head = head;
    f->len = (size_t)len;
    return n >= head + len ? 1 : 0;
}

int rt_ws_request(char *out, size_t cap, const char *host, const char *path, const char *key, const char *api_key) {
    int n = snprintf(out, cap,
                     "GET %s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                     "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\nAuthorization: Bearer %s\r\n\r\n",
                     path, host, key, api_key);
    return n > 0 && (size_t)n < cap ? n : -1;
}

bool rt_ws_accepted(const char *resp) { return strncmp(resp, "HTTP/1.1 101", 12) == 0; }

int rt_ws_head_end(const char *buf, size_t n) {
    for (size_t i = 0; i + 4 <= n; i++)
        if (memcmp(buf + i, "\r\n\r\n", 4) == 0) return (int)(i + 4);
    return -1;
}

// ---------- メッセージ ----------
static void format(jw *w) {   // {"type":"audio/pcmu"}（8 kHz の μ-law）
    jw_key(w, "format");
    jw_obj(w);
    jw_key(w, "type"); jw_str(w, "audio/pcmu");
    jw_obj_end(w);
}

int32_t rt_session(char *out, size_t cap, const char *instructions, const char *voice) {
    jw w;
    jw_init(&w, out, cap);
    jw_obj(&w);
    jw_key(&w, "type"); jw_str(&w, "session.update");
    jw_key(&w, "session"); jw_obj(&w);
    jw_key(&w, "type"); jw_str(&w, "realtime");
    jw_key(&w, "output_modalities"); jw_arr(&w); jw_str(&w, "audio"); jw_arr_end(&w);
    jw_key(&w, "instructions"); jw_str(&w, instructions);
    jw_key(&w, "audio"); jw_obj(&w);
    jw_key(&w, "input"); jw_obj(&w);
    format(&w);
    jw_key(&w, "turn_detection"); jw_obj(&w);   // 話し終わりはサーバーが決めて、そのまま返事を作る
    jw_key(&w, "type"); jw_str(&w, "server_vad");
    jw_key(&w, "threshold"); jw_raw(&w, "0.5", 3);   // 標準。返事の間はマイクを送らない（半二重）ので、エコーを話し始めとみなす心配はない
    jw_key(&w, "prefix_padding_ms"); jw_int(&w, 300);
    jw_key(&w, "silence_duration_ms"); jw_int(&w, 600);
    jw_key(&w, "create_response"); jw_bool(&w, true);
    jw_key(&w, "interrupt_response"); jw_bool(&w, true);   // 返事の間はマイクを送らないので、ふだんは起きない（割り込みは顔のタッチ）
    jw_obj_end(&w);
    jw_obj_end(&w);
    jw_key(&w, "output"); jw_obj(&w);
    format(&w);
    jw_key(&w, "voice"); jw_str(&w, voice);
    jw_obj_end(&w);
    jw_obj_end(&w);
    jw_obj_end(&w);
    jw_obj_end(&w);
    return jw_end(&w);
}

static const char kAppendHead[] = "{\"type\":\"input_audio_buffer.append\",\"audio\":\"", kAppendTail[] = "\"}";

size_t rt_append_cap(size_t n) { return sizeof kAppendHead - 1 + (n + 2) / 3 * 4 + sizeof kAppendTail; }

int32_t rt_append(char *out, size_t cap, const uint8_t *g711, size_t n) {
    if (rt_append_cap(n) > cap) return -1;
    size_t o = sizeof kAppendHead - 1;
    memcpy(out, kAppendHead, o);
    o += rt_b64(g711, n, out + o);
    memcpy(out + o, kAppendTail, sizeof kAppendTail);
    return (int32_t)(o + sizeof kAppendTail - 1);
}

static int32_t type_only(char *out, size_t cap, const char *type) {
    int n = snprintf(out, cap, "{\"type\":\"%s\"}", type);
    return n > 0 && (size_t)n < cap ? n : -1;
}
int32_t rt_cancel(char *out, size_t cap) { return type_only(out, cap, "response.cancel"); }


static bool view(js_val v, RtMsg *m) {
    if (js_type(v) != JS_STR || v.n < 2) return false;
    if (!js_str_view(v, &m->s, &m->n)) m->s = v.p + 1, m->n = v.n - 2;   // エスケープがあれば、そのまま見せる（ログに出すだけ）
    return m->n > 0;
}

RtKind rt_read(const char *buf, size_t n, RtMsg *m) {
    m->s = nullptr, m->n = 0;
    js_val root = js_parse(buf, n), type = js_get(root, "type");
    if (js_str_eq(type, "response.output_audio.delta")) return view(js_get(root, "delta"), m) ? RT_M_AUDIO : RT_M_OTHER;
    if (js_str_eq(type, "session.updated")) return RT_M_SESSION;
    if (js_str_eq(type, "input_audio_buffer.speech_started")) return RT_M_SPEECH;
    if (js_str_eq(type, "response.created")) return RT_M_RESPONSE;
    if (js_str_eq(type, "response.output_audio_transcript.done")) return view(js_get(root, "transcript"), m) ? RT_M_TEXT : RT_M_OTHER;
    if (js_str_eq(type, "response.done")) return RT_M_DONE;
    if (js_str_eq(type, "error")) return view(js_get(js_get(root, "error"), "message"), m), RT_M_ERROR;
    return RT_M_OTHER;
}
