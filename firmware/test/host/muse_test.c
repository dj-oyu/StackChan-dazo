// Muse の VM との命令の受け答え（agent/components/muse_vm/muse_control.c）と、API の本文（muse_api.c）。VM から届くフレームは、ここで組み立てる。
// 暗号と WebSocket は Muse Gadget SDK のもので、SDK の beken/components/mg_wifi/host が試している
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "muse_api.h"
#include "muse_clip.h"
#include "muse_control.h"

#define CHECK(c) ((c) ? (void)0 : (printf("NG %s:%d %s\n", __FILE__, __LINE__, #c), exit(1)))

static const char *echo(js_val p, jw *o) { jw_obj(o); jw_key(o, "n"); jw_int(o, js_count(p)); jw_obj_end(o); return NULL; }
static const char *fail(js_val p, jw *o) { (void)p; jw_obj(o); jw_key(o, "half"); return "busy"; }
static const char *big(js_val p, jw *o) { (void)p; static char s[MUSE_REPLY_MAX]; memset(s, 'z', sizeof s - 1); jw_str(o, s); return NULL; }
static const muse_cmd_t CMDS[] = {{"t.echo", "Echo.", "{\"x\":{\"type\":\"number\"}}", NULL, echo}, {"t.fail", "Fail.", NULL, NULL, fail}, {"t.big", "Big.", NULL, NULL, big}};
static const muse_identity_t ID = {"node-1", "StackChan", "v", "stackchan-test", "Test", CMDS, 3};
static muse_control_t m;
static mglc_t c;
static uint8_t outq[24 * 1024], inq[32 * 1024], got[64 * 1024];
static size_t got_n;

static size_t field(uint8_t *o, int num, const void *d, size_t n) {   // 長さつきの値
    uint8_t *p = o;
    *p++ = (uint8_t)(num << 3 | 2);
    size_t v = n;
    for (; v > 127; v >>= 7) *p++ = (uint8_t)(v | 0x80);
    *p++ = (uint8_t)v;
    memcpy(p, d, n);
    return (size_t)(p - o) + n;
}

static void vm(int kind, const void *body, size_t n) {   // kind 3: 返事（body は 200 などの状態の varint から）、4: 中身
    static uint8_t b[20000], e[20000];
    size_t k = 2 + field(b + 2, kind, body, n);
    b[0] = 1 << 3, b[1] = MGC_CTRL_STREAM;
    k = field(e, 1, b, k);
    CHECK(mglc_in(&c, e, k) == 0);
}

static void chunk(const void *d, size_t n) {
    static uint8_t b[20000];
    vm(4, b, field(b, 1, d, n));
}

static void say(const char *json) {
    static char r[4096];
    const size_t n = strlen(json);
    mgc_le32((uint8_t *)r, (uint32_t)n);
    memcpy(r + 4, json, n);
    chunk(r, 7), chunk(r + 7, n - 3);   // 切れ目は、どこにあってもよい
}

static uint32_t length(const uint8_t **p) {
    uint32_t v = 0;
    for (int s = 0;; s += 7) {
        const uint8_t b = *(*p)++;
        v |= (uint32_t)(b & 0x7f) << s;
        if (!(b & 0x80)) return v;
    }
}

static int opens;

// こちらから送った次の 1 件。なければ ""
static const char *next(uint32_t now) {
    static char one[MUSE_REPLY_MAX + 1];
    static uint8_t e[MUSE_CHUNK_MAX + 64];
    size_t len;
    while (muse_control_step(&m, now), (len = mglc_next_out(&c, e, sizeof e)) > 0) {
        const uint8_t *p = e + 2;   // { 1: サービス, 2: { 1: stream, 2: 頼み か 4: { 1: 中身 } } }
        CHECK(e[0] == 8 && e[1] == MGC_SERVICE_GADGET && *p++ == 0x12);
        length(&p);
        CHECK(p[0] == 8 && p[1] == MGC_CTRL_STREAM);
        p += 2;
        if (*p++ == 0x12) { opens++; continue; }
        length(&p);
        CHECK(*p++ == 0x0a);
        const uint32_t n = length(&p);
        CHECK(p + n == e + len && got_n + n <= sizeof got);
        memcpy(got + got_n, p, n), got_n += n;
    }
    if (got_n < 4) return "";
    const uint32_t n = got[0] | (uint32_t)got[1] << 8;
    CHECK(got_n >= 4 + n);
    memcpy(one, got + 4, n), one[n] = '\0';
    memmove(got, got + 4 + n, got_n -= 4 + n);
    return one;
}

static void start(void) {
    static const uint8_t ok[] = {1 << 3, 0xc8, 1};   // 200
    char id[24], json[128];
    opens = 0, got_n = 0;
    mglc_up(&c, 0);
    const char *r = next(1000);
    CHECK(opens == 1 && strstr(r, "\"method\":\"link.register\"") && strstr(r, "\"node_id\":\"node-1\"") && strstr(r, "\"device_family\":\"gadget\""));
    CHECK(strstr(r, "\"t.echo\":{\"description\":\"Echo.\",\"required\":{\"x\":{\"type\":\"number\"}},\"optional\":{}}"));
    js_str(js_get(js_parse(r, strlen(r)), "id"), id, sizeof id);
    vm(3, ok, sizeof ok);
    snprintf(json, sizeof json, "{\"type\":\"res\",\"id\":\"%s\",\"result\":{\"status\":\"registered\"}}", id);
    say(json);
    CHECK(strcmp(next(1000), "{\"method\":\"link.heartbeat\"}") == 0 && m.link == MUSE_LINK_REGISTERED);
}

static void control(void) {
    mglc_init(&c, NULL, outq, sizeof outq, inq, sizeof inq);
    muse_control_init(&m, &c, &ID, NULL);
    CHECK(!*next(0));
    start();
    say("{\"method\":\"link.invoke\",\"id\":\"a\\\"1\",\"command\":\"t.echo\",\"params\":{\"x\":3}}");
    CHECK(strcmp(next(1000), "{\"method\":\"link.result\",\"id\":\"a\\\"1\",\"ok\":true,\"payload\":{\"n\":1}}") == 0);
    say("{\"method\":\"link.invoke\",\"id\":\"2\",\"command\":\"t.fail\"}");
    CHECK(strcmp(next(1000), "{\"method\":\"link.result\",\"id\":\"2\",\"ok\":false,\"error\":\"busy\"}") == 0);
    say("{\"method\":\"link.invoke\",\"id\":\"3\",\"command\":\"t.big\"}");
    CHECK(strstr(next(1000), "\"ok\":false,\"error\":\"result too large\""));
    say("{\"method\":\"link.invoke\",\"id\":\"4\",\"command\":\"t.none\"}");
    CHECK(strstr(next(1000), "\"ok\":false,\"error\":\"unsupported command\""));
    say("{\"method\":\"link.invoke\",\"command\":\"t.echo\"}"), say("[1,"), say("{\"type\":\"event\",\"event\":\"other\"}");   // どれも返事をしない
    CHECK(!*next(1000));
    static uint8_t junk[8000];   // 長すぎる 1 件は、届き終えるまで読み飛ばす
    mgc_le32(junk, 40000 - 4);
    for (int i = 0; i < 5; i++) chunk(junk, sizeof junk), CHECK(!*next(1000)), memset(junk, 'x', 4);
    for (int i = 0; i < 20; i++) say("{\"method\":\"link.invoke\",\"id\":\"q\",\"command\":\"t.echo\",\"params\":{}}");
    for (int i = 0; i < 20; i++) CHECK(strstr(next(1000), "\"id\":\"q\",\"ok\":true"));
    CHECK(m.invokes == 24 && !*next(1000));
    CHECK(strstr(next(1000 + 24u * 3600u * 1000u), "link.heartbeat"));   // 1 日に 1 回

    mglc_down(&c), muse_control_step(&m, 0);   // 切れてつながり直したら、登録からやり直す
    CHECK(m.link == MUSE_LINK_DOWN);
    start();
    static const uint8_t refused[] = {1 << 3, 0x93, 3};   // 403
    vm(3, refused, sizeof refused);
    CHECK(!*next(1000) && mglc_end_asked(&c));
    mglc_down(&c), muse_control_step(&m, 0);

    mglc_up(&c, 0), got_n = 0;
    CHECK(*next(1000) && !*next(30999) && m.link == MUSE_LINK_OPEN && !*next(31000) && m.link == MUSE_LINK_REFUSED);   // 登録の返事が来ない
    mglc_down(&c), muse_control_step(&m, 0);

    start();
    say("{\"type\":\"event\",\"event\":\"node.unpaired\"}");
    CHECK(!*next(1000) && m.link == MUSE_LINK_UNPAIRED && mglc_end_asked(&c));
    mglc_down(&c), mglc_up(&c, 0);
    CHECK(!*next(1000) && m.link == MUSE_LINK_UNPAIRED);   // もう名乗らない
}

// ---------- 動画を読む ----------

static _Alignas(16) uint8_t file[MUSE_CLIP_MAX];
static muse_clip_t k;

// 送った頼みを 1 つ取り出し、その stream を返す。path と Range を確かめる（range が NULL なら、付いていないこと）
static int asked(const char *path, const char *range) {
    uint8_t e[1024];
    const size_t n = mglc_next_out(&c, e, sizeof e);
    char text[1025] = "";
    for (size_t i = 0; i < n; i++) text[i] = e[i] ? (char)e[i] : '.';
    CHECK(n && strstr(text, "GET") && strstr(text, path));
    CHECK(range ? strstr(text, range) != NULL : strstr(text, "Range") == NULL);
    const uint8_t *p = e + 3;
    length(&p);
    CHECK(*p++ == 8);
    return (int)length(&p);
}

static void frame(int stream, int kind, const void *body, size_t n) {
    static uint8_t b[20000], e[20000];
    b[0] = 1 << 3, b[1] = (uint8_t)stream;
    CHECK(stream < 128 && mglc_in(&c, e, field(e, 1, b, 2 + field(b + 2, kind, body, n))) == 0);
}

// 返事: 状態・ETag・Content-Range と、中身（2 通に分ける）
static void reply(int stream, int status, const char *etag, const char *range, const void *d, size_t n) {
    static uint8_t b[20000], h[200];
    size_t len = 0, hn;
    b[len++] = 1 << 3, b[len++] = (uint8_t)(status | 0x80), b[len++] = (uint8_t)(status >> 7);
    hn = field(h, 1, "ETag", 4), hn += field(h + hn, 2, etag, strlen(etag)), len += field(b + len, 2, h, hn);
    if (range) hn = field(h, 1, "content-range", 13), hn += field(h + hn, 2, range, strlen(range)), len += field(b + len, 2, h, hn);
    frame(stream, 3, b, len);
    len = field(b, 1, d, n / 2), frame(stream, 4, b, len);
    len = field(b, 1, (const uint8_t *)d + n / 2, n - n / 2), b[len++] = 2 << 3, b[len++] = 1, frame(stream, 4, b, len);
}

static bool step(uint32_t now) { muse_control_step(&m, now); return muse_clip_step(&k, &m, now); }
static void clip_start(const char *kind) {
    k = (muse_clip_t){.file = file};
    strcpy(k.kind, kind);
    CHECK(!step(1000) && k.stage == MUSE_CLIP_IDENTITY);
}

static void clip(void) {
#define U "/api/gadget/identity/avatar?variant=idle"
    static const char id[] = "{\"result\":{\"avatar\":{\"video_variants\":{\"idle\":{\"light\":\"" U "&l\",\"dark\":\"" U "&d\"},\"working\":{\"light\":\"" U "&w\"},\"waking\":null,"
                             "\"bad\":{\"dark\":\"/api/gadget/other\"}}}}}";
    static uint8_t movie[MUSE_CLIP_PIECE + 700];
    for (size_t i = 0; i < sizeof movie; i++) movie[i] = (uint8_t)(i * 7 + i / 251);
    char range[64];
    mglc_init(&c, NULL, outq, sizeof outq, inq, sizeof inq);
    muse_control_init(&m, &c, &ID, NULL);
    k = (muse_clip_t){.file = file};
    CHECK(!step(0) && k.stage == MUSE_CLIP_WAIT);   // つながるまで待つ
    start();

    clip_start("");
    int s = asked("/api/gadget/identity", NULL);
    reply(s, 200, "", NULL, id, sizeof id - 1);
    CHECK(step(1000) && k.stage == MUSE_CLIP_READY && strcmp(k.names, "[\"idle\",\"working\",\"bad\"]") == 0);

    clip_start("idle");
    s = asked("/api/gadget/identity", NULL);
    say("{\"method\":\"link.invoke\",\"id\":\"1\",\"command\":\"t.echo\"}");   // 読んでいる間も、命令に答える
    reply(s, 200, "", NULL, id, sizeof id - 1);
    CHECK(strstr(next(1000), "\"id\":\"1\",\"ok\":true"));
    CHECK(!step(1000) && k.stage == MUSE_CLIP_FILE);
    s = asked(U "&d", "bytes=0-32767");
    snprintf(range, sizeof range, "bytes 0-32767/%u", (unsigned)sizeof movie);
    // 1 つの列に収まらないので、中身は 2 回に分けて届く
    static uint8_t b[20000];
    const uint8_t head[] = {1 << 3, 0xce, 1};   // 206
    uint8_t h[200], r[300];
    size_t hn = field(h, 1, "content-range", 13), rn = sizeof head;
    hn += field(h + hn, 2, range, strlen(range));
    memcpy(r, head, rn), rn += field(r + rn, 2, h, hn);
    hn = field(h, 1, "ETag", 4), hn += field(h + hn, 2, "\"v1\"", 4), rn += field(r + rn, 2, h, hn);
    frame(s, 3, r, rn);
    for (size_t at = 0; at < MUSE_CLIP_PIECE; at += 8192) {
        size_t n = field(b, 1, movie + at, 8192);
        if (at + 8192 == MUSE_CLIP_PIECE) b[n++] = 2 << 3, b[n++] = 1;
        frame(s, 4, b, n);
        CHECK(!step(1000));
    }
    CHECK(k.len == MUSE_CLIP_PIECE);
    s = asked(U "&d", "bytes=32768-65535");
    reply(s, 206, "\"v1\"", range, movie + MUSE_CLIP_PIECE, 700);
    CHECK(step(1000) && k.stage == MUSE_CLIP_READY && k.len == sizeof movie && memcmp(file, movie, sizeof movie) == 0);

    static const struct { const char *kind; int status; const char *range, *why; } BAD[] = {
        {"none", 0, NULL, "no such clip"}, {"bad", 0, NULL, "no such clip"}, {"working", 202, NULL, "file refused"}, {"working", 206, NULL, "bad piece"}, {"working", 206, "bytes 0-9/5", "bad piece"}};
    for (size_t i = 0; i < sizeof BAD / sizeof *BAD; i++) {
        clip_start(BAD[i].kind);
        reply(asked("/api/gadget/identity", NULL), 200, "", NULL, id, sizeof id - 1);
        bool done = step(1000);
        if (BAD[i].status) CHECK(!done), reply(asked(U "&w", "bytes=0-"), BAD[i].status, "", BAD[i].range, "0123456789", 10), done = step(1000);
        CHECK(done && k.stage == MUSE_CLIP_FAILED && strcmp(k.why, BAD[i].why) == 0);
    }

    clip_start("idle");   // 途中で絵が替わったら、混ぜない
    reply(asked("/api/gadget/identity", NULL), 200, "", NULL, id, sizeof id - 1);
    CHECK(!step(1000));
    reply(asked(U "&d", "bytes=0-"), 206, "\"v1\"", "bytes 0-9/20", "0123456789", 10);
    CHECK(!step(1000));
    reply(asked(U "&d", "bytes=10-"), 206, "\"v2\"", "bytes 10-19/20", "0123456789", 10);
    CHECK(step(1000) && strcmp(k.why, "file changed") == 0);

    clip_start("idle");   // 返事が来ない。遅れて届いた分は捨て、次は新しい番号で頼む
    s = asked("/api/gadget/identity", NULL);
    CHECK(!step(15999) && step(16000) && strcmp(k.why, "no reply") == 0);
    uint8_t e[256];
    CHECK(mglc_next_out(&c, e, sizeof e) > 0);   // やめる知らせ
    reply(s, 200, "", NULL, "x", 1);
    clip_start("idle");
    CHECK(asked("/api/gadget/identity", NULL) == s + 1 && m.link == MUSE_LINK_REGISTERED);
    mglc_down(&c);
    CHECK(step(1000) && strcmp(k.why, "link down") == 0);
}

static int pick(const char *list, const char *preferred, const char *id, const char *token) {
    char body[1024];
    muse_vm_t v;
    snprintf(body, sizeof body, "{\"vm_list\":%s}", list);
    const int n = muse_pick_vm(body, strlen(body), preferred, &v);
    CHECK(strcmp(v.id, id) == 0 && (n <= 0 || strcmp(v.token, token) == 0));
    return n;
}

static void api(void) {
#define A "{\"vm_id\":\"a\",\"vm_url\":\"wss://x.example/\",\"vm_auth_token\":\"ta\"}"
#define B "{\"vm_id\":\"b\",\"vm_ws_url\":\"wss://y.example/\",\"vm_auth_token\":\"tb\",\"default\":true}"
#define C "{\"vm_id\":\"\",\"vm_url\":\"wss://vm-c.example/\",\"vm_auth_token\":\"tc\"}"
    CHECK(pick("[" A "," B "," C "]", "", "b", "tb") == 3);
    CHECK(pick("[" A "," B "," C "]", "a", "a", "ta") == 3);
    CHECK(pick("[" A "," B "," C "]", "vm-c", "vm-c", "tc") == 3);
    CHECK(pick("[" A "," C "]", "none", "a", "ta") == 2);
    CHECK(pick("[{\"vm_id\":\"n\",\"vm_url\":\"wss://n.example/\"}," C "]", "n", "vm-c", "tc") == 1);   // 鍵のないものは数えない
    CHECK(pick("[{\"vm_url\":\"wss://bad_host.example/\",\"vm_auth_token\":\"t\"}]", "", "", "t") == 1);   // 使える ID がない
    CHECK(pick("[]", "", "", "") == 0 && pick("3", "", "", "") == -1);

    char s[64];
    static muse_pair_t p;
    CHECK(muse_refresh_auth(s, sizeof s, "x:y:abc") && strcmp(s, "Bearer hatch_refresh:abc") == 0);
    CHECK(!muse_refresh_auth(s, sizeof s, "x:") && !muse_refresh_auth(s, 20, "abc"));
    CHECK(muse_refresh_body(s, sizeof s, "n", "k\"") && strcmp(s, "{\"device_id\":\"n\",\"sdk_token\":\"k\\\"\"}") == 0);
    CHECK(muse_refresh_body(s, sizeof s, "n", "") && strcmp(s, "{\"device_id\":\"n\"}") == 0 && !muse_refresh_body(s, 8, "n", ""));
    CHECK(muse_wake_body(s, sizeof s, "v") && strcmp(s, "{\"vm_id\":\"v\"}") == 0);
#define PAIR(j) muse_read_pair(j, strlen(j), &p)
    CHECK(PAIR("{\"access_token\":\"a\",\"refresh_token\":\"r\",\"expires_in\":60}") && strcmp(p.access, "a") == 0 && strcmp(p.refresh, "r") == 0);
    CHECK(!PAIR("{\"access_token\":\"a\"}") && !PAIR("{\"access_token\":\"\",\"refresh_token\":\"r\"}") && !PAIR("{\"access_token\":\"a\\n\",\"refresh_token\":\"r\"}") && !PAIR("x"));
    static char longer[MUSE_ACCESS_MAX + 64];
    const int n = snprintf(longer, sizeof longer, "{\"refresh_token\":\"r\",\"access_token\":\"%0*d\"}", MUSE_ACCESS_MAX + 1, 0);
    CHECK(!muse_read_pair(longer, (size_t)n, &p));
}

int main(void) {
    control();
    clip();
    api();
    printf("muse_test: ok\n");
    return 0;
}
