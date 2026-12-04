// microlink のパケットのフィルター（ml_filter.c）を、cJSON で読む元の版（v2.3.0）と、jscan で読む版
// （patches/microlink.patch）とで比べる。docs/jscan-spec.md 10.9 の段 3。
// 元の版は run.sh が git から取り出し、公開の関数の名前に o_ を付けて組む。同じ規則を両方に読ませ、
// 同じパケットを両方に通して、通す・落とすの答えと数が同じかを見る
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <arpa/inet.h>   // Windows では test/host/shim の小さな写し
#include "cJSON.h"
#include "ml_filter.h"

extern "C" {
void o_ml_filter_init(ml_filter_mode_t mode);
void o_ml_filter_reset(void);
bool o_ml_filter_update_from_map(const cJSON *map_response);
void o_ml_filter_set_local(uint32_t self_ip, const ml_route_t *routes, int n);
void o_ml_filter_set_local6(const uint8_t self6[16], bool exit_node, const ml_route6_t *routes, int n);
bool o_ml_filter_check_inbound(const uint8_t *pkt, size_t len, uint32_t now_ms);
void o_ml_filter_note_outbound(const uint8_t *pkt, size_t len, uint32_t now_ms);
void o_ml_filter_get_stats(ml_filter_stats_t *out);
}

static int g_fail, g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { if (g_fail++ < 30) { \
    printf("FAIL line %d: %s | ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint64_t s_rng = 0xD1B54A32D192ED03ull;
static uint32_t rnd() { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17; return (uint32_t)(s_rng >> 32); }
static uint32_t rn(uint32_t n) { return rnd() % n; }

// 規則とパケットで同じ番地を使い回し、当たる・外れるの両方が起きるようにする
static const uint32_t POOL4[] = {0x64400001, 0x64400002, 0x6440FF10, 0x0A000005, 0xC0A80164, 0x08080808};
static const char *POOL6[] = {"fd7a:115c:a1e0::1", "fd7a:115c:a1e0::2", "fd7a:115c:a1e0:ab12::9", "2001:db8::5"};
static uint32_t pick4() { return rn(5) ? POOL4[rn(6)] : rnd(); }
static std::string ip4s(uint32_t a) {
    char b[20];
    snprintf(b, sizeof b, "%u.%u.%u.%u", a >> 24, (a >> 16) & 255, (a >> 8) & 255, a & 255);
    return b;
}
static std::string pattern() {
    switch (rn(14)) {
    case 0: return "*";
    case 1: return ip4s(pick4()) + "/" + std::to_string(rn(34));
    case 2: { uint32_t a = pick4(), b = pick4(); return ip4s(a < b ? a : b) + "-" + ip4s(a < b ? b : a); }
    case 3: return POOL6[rn(4)];
    case 4: return std::string(POOL6[rn(4)]) + "/" + std::to_string(rn(130));
    case 5: return std::string(POOL6[0]) + "-" + POOL6[1 + rn(3)];
    case 6: return "1.2.3";
    case 7: return "300.1.1.1";
    case 8: return std::string(rn(200), '9');
    default: return ip4s(pick4());
    }
}
static cJSON *wrong() {
    switch (rn(5)) {
    case 0: return cJSON_CreateNull();
    case 1: return cJSON_CreateBool(rn(2));
    case 2: return cJSON_CreateNumber(rn(300));
    case 3: return cJSON_CreateString("x");
    default: return cJSON_CreateObject();
    }
}
static cJSON *strs(int max) {
    cJSON *a = cJSON_CreateArray();
    for (int n = (int)rn((uint32_t)max + 1); n > 0; n--) cJSON_AddItemToArray(a, rn(12) ? cJSON_CreateString(pattern().c_str()) : wrong());
    return a;
}
static cJSON *rule() {
    if (rn(20) == 0) return wrong();
    cJSON *r = cJSON_CreateObject();
    if (rn(10)) cJSON_AddItemToObject(r, "SrcIPs", rn(15) ? strs(3) : wrong());
    if (rn(8)) {   // ない規則は CapGrant だけ（パケットを通さない）
        cJSON *dps = cJSON_CreateArray();
        for (int n = (int)rn(4); n > 0; n--) {
            cJSON *dp = cJSON_CreateObject();
            if (rn(12)) cJSON_AddItemToObject(dp, "IP", rn(10) ? cJSON_CreateString(pattern().c_str()) : wrong());
            if (rn(3)) {
                cJSON *ports = rn(10) ? cJSON_CreateObject() : wrong();
                if (cJSON_IsObject(ports)) {
                    uint32_t f = rn(4) ? rn(1024) : rn(70000), l = rn(4) ? f + rn(100) : rn(70000);
                    if (rn(8)) cJSON_AddNumberToObject(ports, "First", f);
                    if (rn(8)) cJSON_AddNumberToObject(ports, "Last", l);
                }
                cJSON_AddItemToObject(dp, "Ports", ports);
            }
            cJSON_AddItemToArray(dps, rn(15) ? dp : (cJSON_Delete(dp), wrong()));
        }
        cJSON_AddItemToObject(r, "DstPorts", dps);
    }
    if (rn(3) == 0) {
        cJSON *pr = cJSON_CreateArray();
        static const int P[] = {6, 17, 1, 58, 132, 300, 255, 0};
        for (int n = (int)rn(10); n > 0; n--) cJSON_AddItemToArray(pr, rn(10) ? cJSON_CreateNumber(P[rn(8)]) : wrong());
        cJSON_AddItemToObject(r, "IPProto", pr);
    }
    return r;
}
static cJSON *rules() {
    cJSON *a = cJSON_CreateArray();
    for (int n = (int)rn(5); n > 0; n--) cJSON_AddItemToArray(a, rule());
    return a;
}
static std::string gen_update() {
    cJSON *m = cJSON_CreateObject();
    if (rn(2)) cJSON_AddItemToObject(m, "PacketFilter", rn(10) ? rules() : wrong());
    if (rn(2)) {
        cJSON *sets = rn(12) ? cJSON_CreateObject() : wrong();
        if (cJSON_IsObject(sets))
            for (int n = (int)rn(4); n > 0; n--) {
                static const char *NAMES[] = {"base", "*", "app-connector", "a\xc3\xa9", "x"};
                std::string name = rn(10) ? NAMES[rn(5)] : std::string(70 + rn(10), 'n');
                cJSON_AddItemToObject(sets, name.c_str(), rn(4) ? rules() : cJSON_CreateNull());
            }
        cJSON_AddItemToObject(m, "PacketFilters", sets);
    }
    char *s = rn(2) ? cJSON_PrintUnformatted(m) : cJSON_Print(m);
    std::string out(s);
    out += rn(2) ? "\n" : "";   // Go の encoder は最後に改行を付ける
    free(s);
    cJSON_Delete(m);
    return out;
}

alignas(16) static char s_body[1 << 16];
// 行き先の番号。範囲の端（0、65535）と、規則によく出る小さい数に寄せる
static void put_port(uint8_t *p) {
    static const uint16_t PORTS[] = {0, 1, 22, 80, 443, 1023, 1024, 65535};
    uint16_t v = rn(3) ? PORTS[rn(8)] : (uint16_t)rn(1100);
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
static size_t packet(uint8_t *p, bool *outbound) {
    *outbound = rn(5) == 0;
    static const uint8_t PROTOS[] = {6, 17, 1, 58, 132, 47};
    uint8_t proto = PROTOS[rn(6)];
    uint32_t self = POOL4[0];
    size_t l4 = 20;
    if (rn(4) == 0) {   // IPv6
        uint8_t a[16], b[16];
        inet_pton(AF_INET6, POOL6[rn(4)], a);
        inet_pton(AF_INET6, rn(4) ? POOL6[0] : POOL6[rn(4)], b);
        memset(p, 0, 40 + l4);
        p[0] = 0x60;
        p[4] = 0; p[5] = (uint8_t)l4;
        p[6] = proto == 1 ? 58 : proto;
        p[7] = 64;
        memcpy(p + 8, *outbound ? b : a, 16);
        memcpy(p + 24, *outbound ? a : b, 16);
        for (size_t i = 40; i < 40 + l4; i++) p[i] = (uint8_t)rnd();
        p[40] = 0; p[41] = (uint8_t)rn(3);   // 送り元の番号は小さい数に寄せる（行きと帰りが合うように）
        put_port(p + 42);
        return 40 + l4;
    }
    uint32_t src = pick4(), dst = rn(4) ? self : pick4();
    if (*outbound) { uint32_t t = src; src = dst; dst = t; }
    size_t len = 20 + l4;
    memset(p, 0, len);
    p[0] = 0x45;
    p[2] = (uint8_t)(len >> 8); p[3] = (uint8_t)len;
    p[8] = 64;
    p[9] = proto;
    for (int i = 0; i < 4; i++) { p[12 + i] = (uint8_t)(src >> (24 - 8 * i)); p[16 + i] = (uint8_t)(dst >> (24 - 8 * i)); }
    for (size_t i = 20; i < len; i++) p[i] = (uint8_t)rnd();
    p[20] = 0; p[21] = (uint8_t)rn(3);
    put_port(p + 22);
    p[33] = rn(2) ? 0x02 : 0x10;   // TCP の SYN か ACK
    return len;
}

static void same_stats(const char *what) {
    ml_filter_stats_t a, b;
    o_ml_filter_get_stats(&a);
    ml_filter_get_stats(&b);
    CHECK(a.accepted == b.accepted && a.dropped == b.dropped && a.rules == b.rules && a.configured == b.configured,
          "%s: accepted %u/%u dropped %u/%u rules %u/%u", what, a.accepted, b.accepted, a.dropped, b.dropped, a.rules, b.rules);
}

int main() {
    int passed = 0, dropped = 0;   // 答えが片方に偏っていないかを見る
    for (int round = 0; round < 3000; round++) {
        ml_filter_mode_t mode = rn(4) ? ML_FILTER_MODE_ENFORCE : ML_FILTER_MODE_LOG;
        o_ml_filter_reset(); ml_filter_reset();
        o_ml_filter_init(mode); ml_filter_init(mode);
        ml_route_t routes[2] = {};
        int nr = (int)rn(3);
        for (int i = 0; i < nr; i++) { routes[i].net = POOL4[3 + i] & 0xFFFFFF00u; routes[i].len = 24; }
        o_ml_filter_set_local(POOL4[0], routes, nr); ml_filter_set_local(POOL4[0], routes, nr);
        uint8_t self6[16];
        inet_pton(AF_INET6, POOL6[0], self6);
        bool exit6 = rn(4) == 0;
        if (rn(3)) { o_ml_filter_set_local6(self6, exit6, nullptr, 0); ml_filter_set_local6(self6, exit6, nullptr, 0); }

        uint32_t now = rnd() % 100000;
        for (int u = 1 + (int)rn(3); u > 0; u--) {
            std::string body = gen_update();
            cJSON *tree = cJSON_Parse(body.c_str());
            memset(s_body, ' ', sizeof s_body);
            memcpy(s_body, body.data(), body.size());
            js_val root = js_parse(s_body, body.size());
            CHECK(tree && root.p, "parse %s", body.substr(0, 200).c_str());
            bool a = o_ml_filter_update_from_map(tree), b = ml_filter_update_from_map(root);
            CHECK(a == b, "update %d %d %s", a, b, body.substr(0, 300).c_str());
            cJSON_Delete(tree);
            same_stats("after update");

            for (int k = 0; k < 40; k++) {
                uint8_t p[80];
                bool out;
                size_t len = packet(p, &out);
                now += rn(5000);
                if (out) { o_ml_filter_note_outbound(p, len, now); ml_filter_note_outbound(p, len, now); continue; }
                bool x = o_ml_filter_check_inbound(p, len, now), y = ml_filter_check_inbound(p, len, now);
                (x ? passed : dropped)++;
                CHECK(x == y, "inbound %d %d proto %u | %s", x, y, p[0] >> 4 == 6 ? p[6] : p[9], body.substr(0, 300).c_str());
            }
            same_stats("after packets");
        }
    }
    // 名前のない更新と、モードが OFF のとき
    ml_filter_reset();
    ml_filter_init(ML_FILTER_MODE_OFF);
    memcpy(s_body, "{\"PacketFilter\":[]}", 18);
    CHECK(!ml_filter_update_from_map(js_parse(s_body, 18)), "off");
    printf("ml_filter: %d checks, %d failed (packets: %d passed, %d dropped)\n", g_checks, g_fail, passed, dropped);
    return g_fail ? 1 : 0;
}
