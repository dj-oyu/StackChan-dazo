// 実機の試験（console の "jscan"）。docs/jscan-spec.md の 8 章「実機: PIE」。
// 1) PIE 版とスカラー版のマスクが一致するか: 256 通りのバイトを 16 個のレーン全部に置いたものと、ランダムな 16 バイト
// 2) 速い道（jscan_stop_scan_pie）が、止まる字の位置を正しく返すか
// 3) サイクル数: キャッシュに載る 4 KB と、載らない 512 KB（PSRAM）
// 4) jscan.c の全体: 速い版（PIE と文字列の中の速い道）と素朴な版（jscan_fast = false）で、でたらめな文書の
//    受け入れと全部の値の位置が一致するか。本文は揃った置き場の 0〜15 バイト目から置き、前後は紛らわしい字で埋める（4.7）
// 5) 読む速さ: MapResponse の形（短い文字列が多い）と Claude の返事の形（日本語の長い本文）、それぞれ PSRAM の 32 KB
// PIE を使ったタスクはコアに固定されるので、使い捨てのタスクで走らせる
#include <stdio.h>
#include <string.h>
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "jscan.h"
#include "jscan_cls.h"

static uint32_t s_rng = 0x2545F491;
static uint32_t rnd(void) {   // xorshift32（毎回同じ並び）
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}

static int differ(const uint8_t *b, int show) {   // PIE とスカラーで、どれかのマスクが違えば 1。show なら中身を出す
    jscan_cls_t s, p;
    jscan_cls_scalar(b, &s);
    jscan_cls_pie(b, &p);
    if (memcmp(&s, &p, sizeof s) != 0 || jscan_stop_scalar(b) != jscan_stop_pie(b)) {
        if (!show) return 1;
        printf("jscan: differ at");
        for (int i = 0; i < 16; i++) printf(" %02x", b[i]);
        printf(" | scalar q=%04x bs=%04x op=%04x sep=%04x ctrl=%04x pie q=%04x bs=%04x op=%04x sep=%04x ctrl=%04x stop %04x/%04x\n",
               (unsigned)s.q, (unsigned)s.bs, (unsigned)s.op, (unsigned)s.sep, (unsigned)s.ctrl, (unsigned)p.q, (unsigned)p.bs,
               (unsigned)p.op, (unsigned)p.sep, (unsigned)p.ctrl, (unsigned)jscan_stop_scalar(b), (unsigned)jscan_stop_pie(b));
        return 1;
    }
    return 0;
}

static uint8_t pick(void) {   // 半分は分類の境目の字、半分はでたらめ
    static const uint8_t EDGE[] = {'"', '\\', '{', '}', '[', ']', ',', ':', ' ', '\t', '\n', '\r', 0x00, 0x1f, 0x20, 0x21,
                                   0x22 ^ 0x80, 0x5c ^ 0x80, 0x7f, 0x80, 0x9f, 0xa0, 0xa1, 0xff, 0x5a, 0x5e, 0x7a, 0x7c, 0x7e};
    uint32_t r = rnd();
    return (r & 1) ? EDGE[(r >> 1) % sizeof EDGE] : (uint8_t)(r >> 8);
}

// 1 回の f() に何サイクルかかるかの、reps 回のうち最小（割り込みの分を除くため）
#define CYCLES(out, reps, body) do { uint32_t best_ = UINT32_MAX; \
    for (int r_ = 0; r_ < (reps); r_++) { uint32_t t_ = esp_cpu_get_cycle_count(); body; t_ = esp_cpu_get_cycle_count() - t_; \
        if (t_ < best_) best_ = t_; } (out) = best_; } while (0)

static volatile uint32_t s_sink;

static char *g_p, *g_e;   // 4) と 5) の文書を書く位置と終わり
static void put(const char *s) { while (*s && g_p < g_e) *g_p++ = *s++; }
static void gstr(void) {   // \ の並び・文字列の中の \"・止まる字のない長い並び（速い道）を多めに
    static const char *const C[] = {"\\\"", "\\\\", "\\\\\\\\\\\"", "\\u3042", "\\n", "\\ud83d\\ude00", " ", "x"};
    put("\"");
    for (int n = rnd() % 10; n-- > 0;) {
        uint32_t r = rnd();
        if (r & 8) for (int k = r >> 8 & 63; k-- > 0;) put(r & 16 ? "\xe3\x81\x82" : "a");
        else put(C[r & 7]);
    }
    put("\"");
}
static void gval(int d) {
    int n = rnd() % 6;
    if (rnd() & 1) put(" ");
    switch (rnd() % (d < 5 ? 6 : 3)) {
    case 0: put((const char *[]){"-12.5e3", "true", "null", "0"}[rnd() % 4]); break;
    case 1: case 2: gstr(); break;
    case 3: put("["); for (int i = 0; i < n; i++) { if (i) put(","); gval(d + 1); } put("]"); break;
    default: put("{"); for (int i = 0; i < n; i++) { if (i) put(","); gstr(); put(":"); gval(d + 1); } put("}");
    }
}
static uint32_t walk(js_val v, uint32_t h) {   // 値とキーの位置・長さを、木の順にたたみ込む
    h = (h ^ (uint32_t)(uintptr_t)v.p ^ v.n << 20) * 16777619u;
    js_iter it = js_iter_begin(v);
    js_val k, x;
    while (js_next(&it, &k, &x)) h = walk(x, (h ^ (uint32_t)(uintptr_t)k.p) * 16777619u + k.n);
    return h;
}
static int e2e(uint8_t *buf, int docs, int *ok) {   // 4)。buf は 16 に揃った 2 KB 以上。不一致の数
    int bad = 0;
    for (int t = 0; t < docs; t++) {
        unsigned off = rnd() % 16;
        for (int i = 0; i < 2048; i++) buf[i] = (uint8_t)"\"\\{}[],: \x01\x7f\xff"[rnd() % 12];
        g_p = (char *)buf + off, g_e = (char *)buf + 2032;
        gval(0);
        int len = g_p - (char *)buf - (int)off;
        if (len > 0 && rnd() % 3 == 0) buf[off + rnd() % len] = (uint8_t)"\"\\{}[],: \x01ntfu"[rnd() % 14];   // 壊す
        if (len > 0 && rnd() % 4 == 0) len = rnd() % len;   // 切り詰める
        const char *d = (const char *)buf + off;
        jscan_fast = false;
        js_val a = js_parse(d, len);
        uint32_t ha = a.p ? walk(a, 1) : 0;
        jscan_fast = true;
        js_val b = js_parse(d, len);
        if (a.p != b.p || a.n != b.n || ha != (b.p ? walk(b, 1) : 0))
            if (bad++ < 4) printf("jscan: e2e differ off=%u len=%d accept %d/%d\n", off, len, a.p != NULL, b.p != NULL);
        *ok += a.p != NULL;
        if (t % 256 == 255) vTaskDelay(1);   // 同じコアの IDLE を止めない
    }
    return bad;
}

static void probe(void *arg) {
    (void)arg;
    static uint8_t blk[16] __attribute__((aligned(16)));
    int bad = 0, cases = 0;
    static const uint8_t BACK[] = {'a', ' ', '"', '\\', 0x00, 0xff, 0x7b};
    for (unsigned k = 0; k < sizeof BACK; k++)   // 1) 地の字の上に、1 つのレーンだけ 256 通り
        for (int lane = 0; lane < 16; lane++)
            for (int v = 0; v < 256; v++) {
                memset(blk, BACK[k], 16);
                blk[lane] = (uint8_t)v;
                bad += differ(blk, bad < 8);
                cases++;
            }
    for (int n = 0; n < 200000; n++) {   //    ランダムな 16 バイト
        for (int i = 0; i < 16; i++) blk[i] = pick();
        bad += differ(blk, bad < 8);
        cases++;
    }

    enum { HOT = 4096, COLD = 512 * 1024 };
    uint8_t *buf = heap_caps_aligned_alloc(16, COLD, MALLOC_CAP_SPIRAM);
    if (!buf) {
        printf("{\"jscan_probe\":{\"error\":\"no_psram\"}}\n");
        vTaskDelete(NULL);
    }
    memset(buf, 'a', COLD);   // 2) 止まる字を 1 つだけ、全部の位置に置いて、速い道の答えを見る
    int scan_bad = 0;
    for (int at = 0; at < HOT; at++) {
        uint8_t was = buf[at];
        buf[at] = (uint8_t)"\"\\\n"[at % 3];
        uint32_t got = jscan_stop_scan_pie(buf, HOT / 16);
        if (got != (uint32_t)at / 16) scan_bad++;
        buf[at] = was;
    }
    if (jscan_stop_scan_pie(buf, HOT / 16) != HOT / 16) scan_bad++;

    // 3) サイクル数。JSON らしい字を並べる（分類の速さは中身によらない。cls の珍しい字の道だけが変わる）
    for (int i = 0; i < COLD; i++) buf[i] = "{\"Key\":\"nodekey:9f3a\",\"ID\":123,\"Online\":true}, "[i % 48];
    jscan_cls_t c;
    uint32_t cls_pie, cls_sc, stop_pie, stop_sc, scan_hot, scan_cold, sc_cold;
    CYCLES(cls_pie, 8, for (int i = 0; i < HOT; i += 16) jscan_cls_pie(buf + i, &c));
    CYCLES(cls_sc, 8, for (int i = 0; i < HOT; i += 16) { jscan_cls_scalar(buf + i, &c); s_sink += c.q; });
    CYCLES(stop_pie, 8, for (int i = 0; i < HOT; i += 16) s_sink += jscan_stop_pie(buf + i));
    CYCLES(stop_sc, 8, for (int i = 0; i < HOT; i += 16) s_sink += jscan_stop_scalar(buf + i));
    memset(buf, 'a', COLD);   // 速い道は、止まる字のない本文（日本語の長い文字列の代わり）で測る
    CYCLES(scan_hot, 8, s_sink += jscan_stop_scan_pie(buf, HOT / 16));
    CYCLES(scan_cold, 2, s_sink += jscan_stop_scan_pie(buf, COLD / 16));
    CYCLES(sc_cold, 2, for (int i = 0; i < COLD; i += 16) s_sink += jscan_stop_scalar(buf + i));

    int ok = 0, e2e_bad = e2e(buf, 5000, &ok);
    g_p = (char *)buf, g_e = g_p + 32768;   // 5) MapResponse の形
    put("{\"Peers\":[");
    for (int i = 0; g_p < g_e - 160; i++) put(i ? ",{\"Key\":\"nodekey:9f3a5c\",\"ID\":123456,\"Online\":true,\"Addresses\":[\"100.64.0.1/32\"],\"Name\":\"h.ts.net.\"}" : "{}");
    put("]}");
    int mlen = g_p - (char *)buf;
    char *text = (char *)buf + 65536;   // Claude の返事の形
    g_p = text, g_e = text + 32768;
    put("{\"content\":[{\"type\":\"text\",\"text\":\"");
    while (g_p < g_e - 64) put("\xe3\x81\x82\xe3\x81\x84\xe3\x81\x86\xe3\x80\x81" "abc 123\xe3\x80\x82");
    put("\\n\"}],\"stop_reason\":\"end_turn\"}");
    int tlen = g_p - text;
    uint32_t pm[2], pt[2], gt[2];
    for (int f = 0; f < 2; f++) {   // 0: 素朴な版、1: 速い版
        jscan_fast = f;
        CYCLES(pm[f], 4, s_sink += js_parse((char *)buf, mlen).n);
        CYCLES(pt[f], 4, s_sink += js_parse(text, tlen).n);
        js_val r = js_parse(text, tlen);
        CYCLES(gt[f], 4, s_sink += js_get(r, "stop_reason").n);
    }
    jscan_fast = true;
    free(buf);

    // 1 バイトあたりのサイクル数を 100 倍で出す（小数を printf しないため）
    printf("{\"jscan_probe\":{\"cases\":%d,\"mismatch\":%d,\"scan_mismatch\":%d,"
           "\"cyc_x100_per_byte\":{\"cls_pie\":%u,\"cls_scalar\":%u,\"stop_pie\":%u,\"stop_scalar\":%u,"
           "\"scan_pie_hot\":%u,\"scan_pie_psram\":%u,\"stop_scalar_psram\":%u},"
           "\"e2e\":{\"docs\":5000,\"accepted\":%d,\"mismatch\":%d},\"parse_cyc_x100_per_byte\":{\"map_bytes\":%d,"
           "\"map_fast\":%u,\"map_scalar\":%u,\"text_bytes\":%d,\"text_fast\":%u,\"text_scalar\":%u,\"get_after_text_fast\":%u,"
           "\"get_after_text_scalar\":%u},\"stack_free\":%u}}\n",
           cases, bad, scan_bad, (unsigned)(cls_pie * 100ull / HOT), (unsigned)(cls_sc * 100ull / HOT),
           (unsigned)(stop_pie * 100ull / HOT), (unsigned)(stop_sc * 100ull / HOT), (unsigned)(scan_hot * 100ull / HOT),
           (unsigned)(scan_cold * 100ull / COLD), (unsigned)(sc_cold * 100ull / COLD), ok, e2e_bad, mlen,
           (unsigned)(pm[1] * 100ull / mlen), (unsigned)(pm[0] * 100ull / mlen), tlen, (unsigned)(pt[1] * 100ull / tlen),
           (unsigned)(pt[0] * 100ull / tlen), (unsigned)(gt[1] * 100ull / tlen), (unsigned)(gt[0] * 100ull / tlen),
           (unsigned)uxTaskGetStackHighWaterMark(NULL));
    fflush(stdout);
    vTaskDelete(NULL);
}

void jscan_probe_start(void) {
    if (xTaskCreatePinnedToCore(probe, "jscan", 4096, NULL, 1, NULL, 1) != pdPASS)
        printf("{\"jscan_probe\":{\"error\":\"no_task\"}}\n");
}
