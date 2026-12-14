// microlink の JSON（agent/components/ml_json）のテスト。docs/jscan-spec.md 10.9 の段 1。
// 答え合わせの相手は「今の microlink のコード」である。ml_coord.c（v2.3.0）の cJSON で読む箇所を、ログとキューを除いて
// 下の ref_* に写し、でたらめな MapResponse を両方で読んで結果を比べる。本物の MapResponse（鍵と IP を含む）は使わない
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "cJSON.h"
#include "ml_json.h"

static int g_fail, g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { if (g_fail++ < 30) { \
    printf("FAIL line %d: %s | ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } } while (0)

static uint64_t s_rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd() { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17; return (uint32_t)(s_rng >> 32); }
static uint32_t rn(uint32_t n) { return rnd() % n; }

// IPv6 を直す関数（実機は lwIP）。両方に同じものを渡す。16 進と ":" だけの 2〜47 字なら直せるとし、字から 16 バイトを作る
static bool ip6_stub(const char *t, uint8_t out[16]) {
    size_t n = strlen(t);
    if (n < 2 || n > 47) return false;
    memset(out, 0, 16);
    for (size_t i = 0; i < n; i++) {
        if (!strchr("0123456789abcdefABCDEF:", t[i])) return false;
        out[i % 16] = (uint8_t)(out[i % 16] * 31 + t[i]);
    }
    return true;
}

// ---- 今の microlink（ml_coord.c v2.3.0）の読み方 ----

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static int hex_to_bytes(const char *hex, uint8_t *bytes, size_t max_len) {
    size_t hex_len = strlen(hex);
    if (hex_len % 2 != 0 || hex_len / 2 > max_len) return -1;
    for (size_t i = 0; i < hex_len / 2; i++) {
        int hi = hex_nibble(hex[i * 2]), lo = hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return -1;
        bytes[i] = (uint8_t)((hi << 4) | lo);
    }
    return (int)(hex_len / 2);
}
static bool parse_key32(const char *hex, uint8_t key[32]) {
    if (hex_to_bytes(hex, key, 32) == 32) return true;
    memset(key, 0, 32);
    return false;
}
// strncpy で cap-1 バイトまで写す。わざと変えた点（5 章・4.3）: あふれたときは字の境目で切る
static void ref_cpy(char *dst, size_t cap, const char *src) {
    size_t len = strlen(src), k = len < cap - 1 ? len : cap - 1;
    if (len > k)
        for (int j = 0; j < 3 && k > 0 && ((uint8_t)src[k] & 0xC0) == 0x80; j++) k--;
    memcpy(dst, src, k);
    dst[k] = 0;
}

static cJSON *ref_peer_list(cJSON *root, bool *full) {
    *full = false;
    cJSON *peers = cJSON_GetObjectItem(root, "Peers");
    if (peers && cJSON_IsArray(peers)) *full = true;
    if (!peers) peers = cJSON_GetObjectItem(root, "PeersChanged");
    if (!peers) {
        peers = cJSON_GetObjectItem(root, "peers");
        if (peers && cJSON_IsArray(peers)) *full = true;
    }
    if (!peers || !cJSON_IsArray(peers)) { *full = false; return nullptr; }
    return peers;
}

static void ref_addresses(const cJSON *addresses, uint32_t *ip4, bool *has6, uint8_t ip6[16]) {
    *ip4 = 0;
    *has6 = false;
    memset(ip6, 0, 16);
    if (!addresses) return;
    const cJSON *a;
    cJSON_ArrayForEach(a, addresses) {   // addresses_ip6
        if (!cJSON_IsString(a) || !strchr(a->valuestring, ':')) continue;
        char buf[48];
        size_t n = strcspn(a->valuestring, "/");
        if (n == 0 || n >= sizeof(buf)) continue;
        memcpy(buf, a->valuestring, n);
        buf[n] = '\0';
        if (!ip6_stub(buf, ip6)) { memset(ip6, 0, 16); continue; }
        *has6 = true;
        break;
    }
    if (cJSON_GetArraySize(addresses) > 0) {
        const char *addr = cJSON_GetArrayItem(addresses, 0)->valuestring;
        unsigned a1, b, c, d;
        if (addr && sscanf(addr, "%u.%u.%u.%u", &a1, &b, &c, &d) == 4) *ip4 = (a1 << 24) | (b << 16) | (c << 8) | d;
    }
}

static int valueint(const cJSON *n) { return n->valueint; }   // cJSON は int の範囲に丸めて持つ

static void ref_endpoints(const cJSON *endpoints, ml_json_peer_t *u) {
    if (!endpoints) return;
    int ep_count = 0;
    const cJSON *ep;
    cJSON_ArrayForEach(ep, endpoints) {
        if (ep_count >= ML_JSON_MAX_EP) break;
        unsigned ea, eb, ec, ed, eport;
        if (ep->valuestring && sscanf(ep->valuestring, "%u.%u.%u.%u:%u", &ea, &eb, &ec, &ed, &eport) == 5) {
            u->ep[ep_count].ip = (ea << 24) | (eb << 16) | (ec << 8) | ed;
            u->ep[ep_count].port = (uint16_t)eport;
            ep_count++;
        }
    }
    u->n_ep = ep_count;
}

static void ref_key(const cJSON *k, const char *prefix, bool *has, bool *valid, uint8_t key[32]) {
    if (!k || !cJSON_IsString(k) || !k->valuestring) return;
    const char *hex = k->valuestring;
    if (strncmp(hex, prefix, strlen(prefix)) == 0) hex += strlen(prefix);
    if (has) *has = true;
    *valid = parse_key32(hex, key);
}

static void ref_peer(const cJSON *peer, bool patch, ml_json_peer_t *u) {
    memset(u, 0, sizeof *u);
    const cJSON *id = cJSON_GetObjectItem(peer, patch ? "NodeID" : "ID");
    if (id && cJSON_IsNumber(id)) { u->has_id = true; u->id = (int64_t)id->valuedouble; }
    if (!patch) {
        const cJSON *name = cJSON_GetObjectItem(peer, "Name");
        if (name && name->valuestring) {
            ref_cpy(u->name, sizeof u->name, name->valuestring);
            size_t hlen = strlen(u->name);
            if (hlen > 0 && u->name[hlen - 1] == '.') u->name[hlen - 1] = '\0';
        }
    }
    ref_key(cJSON_GetObjectItem(peer, "Key"), "nodekey:", &u->has_key, &u->key_valid, u->key);
    ref_key(cJSON_GetObjectItem(peer, "DiscoKey"), "discokey:", nullptr, &u->disco_valid, u->disco);
    if (!patch) ref_addresses(cJSON_GetObjectItem(peer, "Addresses"), &u->vpn_ip, &u->has_ip6, u->ip6);
    const cJSON *online = cJSON_GetObjectItem(peer, "Online");
    if (!patch || online) { u->online = cJSON_IsTrue(online); u->online_valid = true; }
    const cJSON *hd = cJSON_GetObjectItem(peer, patch ? "DERPRegion" : "HomeDERP");
    if (hd && cJSON_IsNumber(hd) && valueint(hd) > 0) {
        u->derp_region = (uint16_t)valueint(hd);
    } else {
        const cJSON *derp = cJSON_GetObjectItem(peer, "DERP");
        unsigned dr;
        if (derp && derp->valuestring && sscanf(derp->valuestring, "127.3.3.40:%u", &dr) == 1) u->derp_region = (uint16_t)dr;
    }
    ref_endpoints(cJSON_GetObjectItem(peer, "Endpoints"), u);
}

static ml_json_rm_t ref_removed(const cJSON *item, int64_t *id, uint8_t key[32]) {
    if (cJSON_IsNumber(item)) { *id = (int64_t)item->valuedouble; return ML_JSON_RM_ID; }
    if (!(cJSON_IsString(item) && item->valuestring)) return ML_JSON_RM_SKIP;
    const char *hex = item->valuestring;
    if (strncmp(hex, "nodekey:", 8) == 0) hex += 8;
    return parse_key32(hex, key) ? ML_JSON_RM_KEY : ML_JSON_RM_BADKEY;
}

static void ref_self(const cJSON *node, ml_json_self_t *s) {
    memset(s, 0, sizeof *s);
    ref_addresses(cJSON_GetObjectItem(node, "Addresses"), &s->vpn_ip, &s->has_ip6, s->ip6);
    const cJSON *home_derp = cJSON_GetObjectItem(node, "HomeDERP");
    if (home_derp && cJSON_IsNumber(home_derp) && valueint(home_derp) > 0) {
        s->home_derp = (uint16_t)valueint(home_derp);
    } else {
        const cJSON *self_derp = cJSON_GetObjectItem(node, "DERP");
        if (self_derp && self_derp->valuestring) {
            const char *colon = strrchr(self_derp->valuestring, ':');
            if (colon) {
                int region = atoi(colon + 1);
                if (region > 0) s->home_derp = (uint16_t)region;
            }
        }
    }
    const cJSON *key_expiry = cJSON_GetObjectItem(node, "KeyExpiry");
    int yr, mo, dy, hr, mn, sc;
    if (key_expiry && key_expiry->valuestring &&
        sscanf(key_expiry->valuestring, "%d-%d-%dT%d:%d:%d", &yr, &mo, &dy, &hr, &mn, &sc) >= 6 &&
        yr >= 1970 && yr <= 2200 && mo >= 1 && mo <= 12 && dy >= 1 && dy <= 31 &&
        hr >= 0 && hr <= 23 && mn >= 0 && mn <= 59 && sc >= 0 && sc <= 60) {
        int64_t days = 0;
        for (int y = 1970; y < yr; y++) days += (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0)) ? 366 : 365;
        static const int mdays[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        for (int m = 1; m < mo; m++) {
            days += mdays[m];
            if (m == 2 && (yr % 4 == 0 && (yr % 100 != 0 || yr % 400 == 0))) days++;
        }
        days += dy - 1;
        s->has_expiry = true;
        s->expiry = days * 86400 + hr * 3600 + mn * 60 + sc;
    }
    const cJSON *expired = cJSON_GetObjectItem(node, "Expired");
    s->expired = expired && cJSON_IsTrue(expired);
}

static int ref_challenge(const cJSON *root, uint8_t key[32]) {
    const cJSON *c = cJSON_GetObjectItem(root, "nodeKeyChallenge");
    if (!c || !cJSON_IsString(c) || strncmp(c->valuestring, "chalpub:", 8) != 0) return 0;
    return parse_key32(c->valuestring + 8, key) ? 1 : -1;
}

static int ref_derp(const cJSON *root, ml_json_derp_region_t *out, int max) {
    const cJSON *derp_map = cJSON_GetObjectItem(root, "DERPMap");
    if (!derp_map) return -1;
    const cJSON *regions = cJSON_GetObjectItem(derp_map, "Regions");
    if (!regions) return -1;
    int count = 0;
    const cJSON *region_obj;
    cJSON_ArrayForEach(region_obj, regions) {
        if (count >= max) break;
        ml_json_derp_region_t *r = &out[count];
        memset(r, 0, sizeof(*r));
        const cJSON *rid = cJSON_GetObjectItem(region_obj, "RegionID");
        if (rid) r->region_id = (uint16_t)rid->valuedouble;
        const cJSON *rcode = cJSON_GetObjectItem(region_obj, "RegionCode");
        if (rcode && rcode->valuestring) ref_cpy(r->code, sizeof r->code, rcode->valuestring);
        const cJSON *avoid = cJSON_GetObjectItem(region_obj, "Avoid");
        if (avoid && cJSON_IsTrue(avoid)) r->avoid = true;
        const cJSON *nodes = cJSON_GetObjectItem(region_obj, "Nodes");
        if (nodes) {
            const cJSON *node_obj;
            cJSON_ArrayForEach(node_obj, nodes) {
                if (r->node_count >= ML_JSON_MAX_DERP_NODES) break;
                ml_json_derp_node_t *n = &r->nodes[r->node_count];
                memset(n, 0, sizeof(*n));
                const cJSON *v;
                if ((v = cJSON_GetObjectItem(node_obj, "HostName")) && v->valuestring) ref_cpy(n->hostname, sizeof n->hostname, v->valuestring);
                if ((v = cJSON_GetObjectItem(node_obj, "IPv4")) && v->valuestring) ref_cpy(n->ipv4, sizeof n->ipv4, v->valuestring);
                if ((v = cJSON_GetObjectItem(node_obj, "IPv6")) && v->valuestring) ref_cpy(n->ipv6, sizeof n->ipv6, v->valuestring);
                if ((v = cJSON_GetObjectItem(node_obj, "STUNPort"))) n->stun_port = (uint16_t)v->valuedouble;
                if ((v = cJSON_GetObjectItem(node_obj, "DERPPort"))) n->derp_port = (uint16_t)v->valuedouble;
                if ((v = cJSON_GetObjectItem(node_obj, "STUNOnly")) && cJSON_IsTrue(v)) n->stun_only = true;
                r->node_count++;
            }
        }
        count++;
    }
    return count;
}

// ---- 置き場と比べ方 ----

// 本文を、揃った置き場に置く（jscan の 4.7）。後ろは紛らわしい字で埋め、長さだけで読むことを確かめる
alignas(16) static char s_body[1 << 18];
static js_val place(const std::string &b) {
    memset(s_body, '"', sizeof s_body);
    memcpy(s_body, b.data(), b.size());
    return js_parse(s_body, b.size());
}
static std::string text_of(js_val v) {
    static char t[8192];
    int32_t n = js_str(v, t, sizeof t);
    return n < 0 ? std::string("<none>") : std::string(t, (size_t)n);
}
static std::string hexdump(const void *p, size_t n) {
    std::string s;
    char b[4];
    for (size_t i = 0; i < n; i++) { snprintf(b, sizeof b, "%02x", ((const uint8_t *)p)[i]); s += b; }
    return s;
}
#define SAME(a, b, what) CHECK(memcmp(&(a), &(b), sizeof(a)) == 0, "%s\n  cJSON %s\n  jscan %s", what, \
                               hexdump(&(a), sizeof(a)).c_str(), hexdump(&(b), sizeof(b)).c_str())

// 1 つの本文を両方で読み、全部の結果を比べる
static void compare(const std::string &body) {
    cJSON *root = cJSON_Parse(body.c_str());
    js_val jroot = place(body);
    CHECK((root != nullptr) == (jroot.p != nullptr), "parse %s", body.substr(0, 200).c_str());
    if (!root || !jroot.p) { cJSON_Delete(root); return; }

    bool rfull, jfull;
    const cJSON *rl = ref_peer_list(root, &rfull);
    js_val jl = ml_json_peer_list(jroot, &jfull);
    CHECK((rl != nullptr) == (jl.p != nullptr) && rfull == jfull, "peer list %s", body.substr(0, 200).c_str());
    if (rl && jl.p) {
        const cJSON *rp = rl->child;
        js_iter it = js_iter_begin(jl);
        js_val jp;
        for (; rp && js_next(&it, NULL, &jp); rp = rp->next) {
            ml_json_peer_t a, b;
            ref_peer(rp, false, &a);
            ml_json_peer(jp, false, ip6_stub, &b);
            SAME(a, b, "peer");
        }
        CHECK(!rp && !js_next(&it, NULL, &jp), "peer count");
    }

    const cJSON *rpa = cJSON_GetObjectItem(root, "PeersChangedPatch");
    js_val jpa = js_get(jroot, "PeersChangedPatch");
    if (rpa && cJSON_IsArray(rpa)) {
        CHECK(js_type(jpa) == JS_ARR, "patch list");
        js_iter it = js_iter_begin(jpa);
        js_val jp;
        for (const cJSON *rp = rpa->child; rp && js_next(&it, NULL, &jp); rp = rp->next) {
            CHECK(cJSON_IsObject(rp) == (js_type(jp) == JS_OBJ), "patch type");
            if (!cJSON_IsObject(rp)) continue;
            ml_json_peer_t a, b;
            ref_peer(rp, true, &a);
            ml_json_peer(jp, true, ip6_stub, &b);
            SAME(a, b, "patch");
        }
    }

    const cJSON *rrm = cJSON_GetObjectItem(root, "PeersRemoved");
    if (rrm && cJSON_IsArray(rrm)) {
        js_iter it = js_iter_begin(js_get(jroot, "PeersRemoved"));
        js_val jv;
        for (const cJSON *ri = rrm->child; ri; ri = ri->next) {
            CHECK(js_next(&it, NULL, &jv), "removed count");
            int64_t ia = 0, ib = 0;
            uint8_t ka[32] = {0}, kb[32] = {0};
            ml_json_rm_t ra = ref_removed(ri, &ia, ka), rb = ml_json_removed(jv, &ib, kb);
            CHECK(ra == rb && ia == ib && memcmp(ka, kb, 32) == 0, "removed %d %d", ra, rb);
        }
    }

    const cJSON *rnode = cJSON_GetObjectItem(root, "Node");
    if (rnode) {
        ml_json_self_t a, b;
        ref_self(rnode, &a);
        ml_json_self(js_get(jroot, "Node"), ip6_stub, &b);
        SAME(a, b, "self");
    }

    ml_json_register_t reg;
    ml_json_register(jroot, &reg);
    const cJSON *e = cJSON_GetObjectItem(root, "Error");
    bool rerr = e && cJSON_IsString(e) && e->valuestring[0];
    CHECK(rerr == (reg.error.p != nullptr) && (!rerr || text_of(reg.error) == e->valuestring), "Error");
    const cJSON *au = cJSON_GetObjectItem(root, "MachineAuthorized");
    CHECK(reg.authorized == (cJSON_IsTrue(au) ? 1 : cJSON_IsFalse(au) ? 0 : -1), "MachineAuthorized %d", reg.authorized);
    const cJSON *url = cJSON_GetObjectItem(root, "AuthURL");
    bool rurl = cJSON_IsString(url) && url->valuestring[0];
    CHECK(rurl == (reg.auth_url.p != nullptr) && (!rurl || text_of(reg.auth_url) == url->valuestring), "AuthURL");
    CHECK((rnode != nullptr) == (reg.node.p != nullptr), "Node");

    uint8_t ca[32] = {0}, cb[32] = {0};
    int ra = ref_challenge(root, ca), rb = ml_json_challenge(jroot, cb);
    CHECK(ra == rb && memcmp(ca, cb, 32) == 0, "challenge %d %d", ra, rb);

    static ml_json_derp_region_t da[40], db[40];
    memset(da, 0x55, sizeof da);
    memset(db, 0x55, sizeof db);
    int max = 1 + (int)rn(36);
    int na = ref_derp(root, da, max), nb = ml_json_derp(jroot, db, max);
    CHECK(na == nb, "derp count %d %d", na, nb);
    for (int i = 0; i < na && i < nb; i++) SAME(da[i], db[i], "derp region");
    cJSON_Delete(root);
}

// ---- でたらめな MapResponse ----

static std::string rtext(int maxlen) {
    static const char *U8[] = {"あ", "é", "😀", "漢"};
    std::string s;
    for (int n = (int)rn((uint32_t)maxlen + 1); n > 0; n--) {
        uint32_t r = rn(10);
        if (r == 0) s += (char)(1 + rn(31));
        else if (r == 1) s += "\"\\/:.-"[rn(6)];
        else if (r == 2) s += U8[rn(4)];
        else s += (char)(0x20 + rn(0x5f));
    }
    return s;
}
static std::string hex(int digits) {
    std::string s;
    for (int i = 0; i < digits; i++) s += "0123456789abcdefABCDEF"[rn(rn(4) ? 16 : 22)];
    return s;
}
static std::string rkey(const char *prefix) {
    switch (rn(8)) {
    case 0: return hex(64);
    case 1: return std::string(prefix) + hex(62 + (int)rn(5));   // 長さが違う
    case 2: { std::string k = std::string(prefix) + hex(64); k[strlen(prefix) + rn(64)] = "xg -"[rn(4)]; return k; }
    case 3: return rtext(12);
    default: return std::string(prefix) + hex(64);
    }
}
static std::string ip4() {
    char b[48];
    snprintf(b, sizeof b, "%u.%u.%u.%u", rn(4) ? 100 : rn(300), rn(256), rn(256), rn(256));
    return b;
}
static std::string rip(bool cidr) {
    switch (rn(7)) {
    case 0: return "fd7a:115c:a1e0::" + hex(1 + (int)rn(4)) + (cidr ? "/128" : "");
    case 1: return "zz:" + hex(3);
    case 2: return ":" + std::string(cidr ? "/1" : "");
    case 3: return rtext(10);
    default: return ip4() + (cidr && rn(3) ? "/32" : "");
    }
}
static std::string rendpoint() {
    char b[32];
    snprintf(b, sizeof b, ":%u", rn(4) ? rn(65536) : rn(200000));
    switch (rn(6)) {
    case 0: return "[fd7a::" + hex(2) + "]" + b;
    case 1: return rtext(16);
    case 2: return ip4();
    default: return ip4() + b;
    }
}
// ID は 15 桁まで。cJSON は 16 桁の数を "1.23e+15" の形で書くことがあり、jscan はそれを整数とみなさない（Go の Tailscale は書かない）
static double rint_(double lo, double hi) { return lo + (double)(((uint64_t)rnd() << 21 ^ rnd()) % (uint64_t)(hi - lo + 1)); }

// 型を取り違えた値（null、真偽、数、文字列、配列、オブジェクト）
static cJSON *wrong() {
    switch (rn(6)) {
    case 0: return cJSON_CreateNull();
    case 1: return cJSON_CreateBool(rn(2));
    case 2: return cJSON_CreateNumber(rint_(0, 99));   // 負の数を uint16_t に直すのは C では未定義なので避ける
    case 3: return cJSON_CreateString(rtext(8).c_str());
    case 4: { cJSON *a = cJSON_CreateArray(); cJSON_AddItemToArray(a, cJSON_CreateString(ip4().c_str())); return a; }
    default: { cJSON *o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "x", "y"); return o; }
    }
}
// キーを足す（たまに型を取り違える、たまに足さない）
static void put(cJSON *o, const char *k, cJSON *v) {
    if (rn(8) == 0) { cJSON_Delete(v); return; }
    if (rn(10) == 0) { cJSON_Delete(v); v = wrong(); }
    cJSON_AddItemToObject(o, k, v);
}
static cJSON *str_arr(std::string (*f)(), int max) {
    cJSON *a = cJSON_CreateArray();
    for (int n = (int)rn((uint32_t)max + 1); n > 0; n--) cJSON_AddItemToArray(a, rn(12) ? cJSON_CreateString(f().c_str()) : wrong());
    return a;
}
static std::string addr() { return rip(true); }
static cJSON *gen_peer(bool patch) {
    if (rn(15) == 0) return wrong();
    cJSON *p = cJSON_CreateObject();
    if (rn(6) == 0) put(p, "Junk", wrong());
    put(p, patch ? "NodeID" : "ID", cJSON_CreateNumber(rint_(0, 999999999999999.0)));
    put(p, "Name", cJSON_CreateString((rn(5) ? "host-" + rtext(rn(6) ? 20 : 90) : rtext(70)).append(rn(2) ? "." : "").c_str()));
    put(p, "Key", cJSON_CreateString(rkey("nodekey:").c_str()));
    put(p, "DiscoKey", cJSON_CreateString(rkey("discokey:").c_str()));
    put(p, "Addresses", str_arr(addr, 3));
    put(p, "Online", cJSON_CreateBool(rn(2)));
    put(p, patch ? "DERPRegion" : "HomeDERP", cJSON_CreateNumber(rn(3) ? rint_(-3, 40) : rint_(-1e12, 1e12)));
    char derp[32];
    snprintf(derp, sizeof derp, rn(4) ? "127.3.3.40:%u" : "%u", rn(100));
    put(p, "DERP", cJSON_CreateString(derp));
    put(p, "Endpoints", str_arr(rendpoint, 11));
    return p;
}
static std::string expiry() {
    char b[48];
    if (rn(6) == 0) return rtext(20);
    snprintf(b, sizeof b, "%d-%d-%dT%d:%d:%d%s", (int)rint_(1960, 2210), (int)rint_(0, 13), (int)rint_(0, 32),
             (int)rint_(-1, 24), (int)rint_(-1, 60), (int)rint_(-1, 61), rn(2) ? "Z" : ".5+09:00");
    return b;
}
static cJSON *gen_region() {
    if (rn(20) == 0) return wrong();
    cJSON *r = cJSON_CreateObject();
    put(r, "RegionID", cJSON_CreateNumber(rint_(0, 65535)));
    put(r, "RegionCode", cJSON_CreateString(rtext(rn(4) ? 6 : 12).c_str()));
    put(r, "Avoid", cJSON_CreateBool(rn(4) == 0));
    cJSON *nodes = cJSON_CreateArray();
    for (int n = (int)rn(7); n > 0; n--) {
        cJSON *nd = cJSON_CreateObject();
        put(nd, "HostName", cJSON_CreateString(("derp" + rtext(rn(5) ? 20 : 80)).c_str()));
        put(nd, "IPv4", cJSON_CreateString(rn(5) ? ip4().c_str() : rtext(20).c_str()));
        put(nd, "IPv6", cJSON_CreateString(rip(false).append(rn(5) ? "" : rtext(40)).c_str()));
        put(nd, "STUNPort", cJSON_CreateNumber(rint_(0, 65535)));
        put(nd, "DERPPort", cJSON_CreateNumber(rint_(0, 65535)));
        put(nd, "STUNOnly", cJSON_CreateBool(rn(2)));
        cJSON_AddItemToArray(nodes, rn(15) ? nd : (cJSON_Delete(nd), wrong()));
    }
    put(r, "Nodes", nodes);
    return r;
}
static std::string gen_map() {
    cJSON *m = cJSON_CreateObject();
    if (rn(3) == 0) cJSON_AddBoolToObject(m, "KeepAlive", true);
    // 小文字の "peers" はほかと一緒に置かない。cJSON は大文字小文字を区別しないので、"Peers" を引くと "peers" が当たる（5 章）
    static const char *lists[] = {"Peers", "PeersChanged", "peers"};
    uint32_t which = rn(6), want[] = {which == 0 || which == 3, which == 1 || which == 3, which == 2};
    for (int i = 0; i < 3; i++)
        if (want[i]) {
            cJSON *a = cJSON_CreateArray();
            for (int n = (int)rn(6); n > 0; n--) cJSON_AddItemToArray(a, gen_peer(false));
            put(m, lists[i], a);
        }
    if (rn(3) == 0) {
        cJSON *a = cJSON_CreateArray();
        for (int n = (int)rn(5); n > 0; n--) cJSON_AddItemToArray(a, gen_peer(true));
        put(m, "PeersChangedPatch", a);
    }
    if (rn(3) == 0) {
        cJSON *a = cJSON_CreateArray();
        for (int n = (int)rn(5); n > 0; n--)
            cJSON_AddItemToArray(a, rn(3) ? cJSON_CreateNumber(rint_(0, 999999999999999.0))
                                          : rn(4) ? cJSON_CreateString(rkey("nodekey:").c_str()) : wrong());
        put(m, "PeersRemoved", a);
    }
    if (rn(2)) {
        cJSON *n = cJSON_CreateObject();
        put(n, "Addresses", str_arr(addr, 3));
        put(n, "HomeDERP", cJSON_CreateNumber(rint_(-3, 40)));
        put(n, "DERP", cJSON_CreateString((rn(3) ? "127.3.3.40:" + std::to_string(rn(30)) + rtext(2) : rtext(8)).c_str()));
        put(n, "Key", cJSON_CreateString(rkey("nodekey:").c_str()));
        put(n, "KeyExpiry", cJSON_CreateString(expiry().c_str()));
        put(n, "Expired", cJSON_CreateBool(rn(5) == 0));
        put(m, "Node", n);
    }
    if (rn(4) == 0) put(m, "Error", cJSON_CreateString(rn(2) ? "" : rtext(30).c_str()));
    if (rn(3) == 0) put(m, "MachineAuthorized", cJSON_CreateBool(rn(2)));
    if (rn(4) == 0) put(m, "AuthURL", cJSON_CreateString(rn(4) ? ("https://login.example/a/" + hex(12)).c_str() : ""));
    if (rn(4) == 0) put(m, "nodeKeyChallenge", cJSON_CreateString(rn(4) ? rkey("chalpub:").c_str() : rtext(10).c_str()));
    if (rn(2)) {
        cJSON *dm = cJSON_CreateObject();
        cJSON *regs = rn(6) ? cJSON_CreateObject() : cJSON_CreateArray();
        for (int n = (int)rn(rn(8) ? 6 : 40); n > 0; n--) {
            char id[16];
            snprintf(id, sizeof id, "%u", rn(1000));
            if (cJSON_IsArray(regs)) cJSON_AddItemToArray(regs, gen_region());
            else cJSON_AddItemToObject(regs, id, gen_region());
        }
        put(dm, "Regions", regs);
        put(m, "DERPMap", dm);
    }
    if (rn(4) == 0) put(m, "Health", str_arr(addr, 2));
    char *s = rn(3) ? cJSON_PrintUnformatted(m) : cJSON_Print(m);
    std::string out(s);
    free(s);
    cJSON_Delete(m);
    return out;
}

// ---- 手で決めた場合 ----

static void hand() {
    const std::string K = "nodekey:" + std::string(64, 'a');
    ml_json_peer_t p;
    bool full;

    // 2^53 を超える ID も丸めずに読む（cJSON の double では 9007199254740992 になる。わざと変えた点）
    js_val root = place("{\"Peers\":[{\"ID\":9007199254740993,\"Key\":\"" + K + "\"}]}");
    js_val l = ml_json_peer_list(root, &full);
    ml_json_peer(js_at(l, 0), false, ip6_stub, &p);
    CHECK(full && p.has_id && p.id == 9007199254740993ll && p.has_key && p.key_valid && p.key[31] == 0xaa, "big id");

    // エスケープを直してから読む。名前は末尾の "." を落とす
    root = place("{\"PeersChanged\":[{\"Name\":\"a\\u00e9b.\",\"Key\":\"nodekey:\\u0061" + std::string(63, 'a') +
                 "\",\"Addresses\":[\"100.64.0.\\u0037/32\",\"fd7a::\\u0031/128\"],\"Endpoints\":[\"1.2.3.4:5\"]}]}");
    l = ml_json_peer_list(root, &full);
    ml_json_peer(js_at(l, 0), false, ip6_stub, &p);
    CHECK(!full && !strcmp(p.name, "a\xc3\xa9" "b") && p.key_valid && p.vpn_ip == 0x64400007u && p.has_ip6 &&
          p.n_ep == 1 && p.ep[0].ip == 0x01020304u && p.ep[0].port == 5 && p.online_valid && !p.online, "escapes %s", p.name);

    // 大文字小文字を区別する。"peers" は別のキーとして引く
    root = place("{\"peers\":[{}],\"PEERS\":5}");
    l = ml_json_peer_list(root, &full);
    CHECK(full && js_count(l) == 1, "lowercase peers");
    root = place("{\"Peers\":{\"a\":1},\"PeersChanged\":[{}]}");   // Peers があれば、配列でなくても PeersChanged を見ない
    l = ml_json_peer_list(root, &full);
    CHECK(!l.p && !full, "Peers not array");

    // Addresses の IPv6 は "/" より前が 47 字まで（48 字は飛ばす）
    root = place("{\"Peers\":[{\"Addresses\":[\"" + std::string(43, 'a') + "::01/128\",\"" + std::string(44, 'b') + "::01/128\"]}]}");
    ml_json_peer(js_at(ml_json_peer_list(root, &full), 0), false, ip6_stub, &p);
    uint8_t want6[16];
    ip6_stub((std::string(43, 'a') + "::01").c_str(), want6);
    CHECK(p.has_ip6 && memcmp(p.ip6, want6, 16) == 0, "ip6 47");

    // 名前があふれたら字の境目で切る（63 バイトに "あ" の 3 バイト目がかかる）
    std::string longname;
    for (int i = 0; i < 25; i++) longname += "あ";
    root = place("{\"Peers\":[{\"Name\":\"x" + longname + "\"}]}");
    ml_json_peer(js_at(ml_json_peer_list(root, &full), 0), false, ip6_stub, &p);
    CHECK(strlen(p.name) == 61, "cut %zu", strlen(p.name));

    // patch の Online がなければ「変わらない」、DERPRegion が 0 以下なら DERP の文字列
    root = place("{\"NodeID\":7,\"DERPRegion\":0,\"DERP\":\"127.3.3.40:12\"}");
    ml_json_peer(root, true, ip6_stub, &p);
    CHECK(p.has_id && p.id == 7 && !p.online_valid && p.derp_region == 12 && !p.has_key, "patch");

    // 大きすぎる HomeDERP は cJSON の valueint と同じく int に丸める
    root = place("{\"HomeDERP\":4294967297}");
    ml_json_peer(root, false, ip6_stub, &p);
    CHECK(p.derp_region == (uint16_t)INT_MAX, "valueint %u", p.derp_region);

    // 登録の返事
    ml_json_register_t r;
    ml_json_register(place("{\"Error\":\"\",\"MachineAuthorized\":false,\"AuthURL\":\"https://x/\\u0061\"}"), &r);
    CHECK(!r.error.p && r.authorized == 0 && text_of(r.auth_url) == "https://x/a" && !r.node.p, "register");

    // KeyExpiry: 2000-03-01T00:00:00Z は 951868800
    ml_json_self_t s;
    ml_json_self(place("{\"KeyExpiry\":\"2000-03-01T00:00:00Z\",\"DERP\":\"x:y:9\",\"Expired\":true}"), ip6_stub, &s);
    CHECK(s.has_expiry && s.expiry == 951868800 && s.home_derp == 9 && s.expired, "self %lld", (long long)s.expiry);

    // DERPMap がなければ -1、Regions が空なら 0
    ml_json_derp_region_t reg[2];
    CHECK(ml_json_derp(place("{\"DERPMap\":null}"), reg, 2) == -1 && ml_json_derp(place("{\"DERPMap\":{\"Regions\":{}}}"), reg, 2) == 0, "derp");

    uint8_t key[32];
    CHECK(ml_json_challenge(place("{\"nodeKeyChallenge\":\"chalpub:" + std::string(64, 'F') + "\"}"), key) == 1 && key[0] == 0xff &&
          ml_json_challenge(place("{\"nodeKeyChallenge\":\"chalpub:12\"}"), key) == -1 && key[0] == 0 &&
          ml_json_challenge(place("{\"nodeKeyChallenge\":\"other\"}"), key) == 0, "challenge");
}

// ---- 書く側（段 2）----
// 今の microlink（do_register・do_fetch_peers・do_start_long_poll・do_send_endpoint_update と add_hostinfo・
// add_endpoints_to_json）が cJSON で組み立てる木を写したもの。ml_json_request の出力とバイトまで比べる

static void ref_hostinfo(const ml_json_req_t *r, cJSON *root) {
    cJSON *hostinfo = cJSON_CreateObject();
    cJSON_AddStringToObject(hostinfo, "Hostname", r->hostname);
    cJSON_AddStringToObject(hostinfo, "OS", r->os);
    cJSON_AddStringToObject(hostinfo, "OSVersion", "ESP-IDF");
    cJSON_AddStringToObject(hostinfo, "GoArch", "arm");
    cJSON *netinfo = cJSON_CreateObject();
    cJSON_AddNumberToObject(netinfo, "PreferredDERP", r->preferred_derp);
    if (r->mapping_varies >= 0) cJSON_AddBoolToObject(netinfo, "MappingVariesByDestIP", r->mapping_varies);
    cJSON_AddItemToObject(hostinfo, "NetInfo", netinfo);
    if (r->n_routes > 0) {
        cJSON *routes = cJSON_CreateArray();
        for (int i = 0; i < r->n_routes; i++) cJSON_AddItemToArray(routes, cJSON_CreateString(r->routes[i]));
        cJSON_AddItemToObject(hostinfo, "RoutableIPs", routes);
    }
    cJSON_AddItemToObject(root, "Hostinfo", hostinfo);
}
static void ref_endpoints_out(const ml_json_req_t *r, cJSON *root) {
    cJSON *ep = cJSON_AddArrayToObject(root, "Endpoints"), *et = cJSON_AddArrayToObject(root, "EndpointTypes");
    for (int i = 0; i < r->n_eps; i++) {
        cJSON_AddItemToArray(ep, cJSON_CreateString(r->eps[i]));
        cJSON_AddItemToArray(et, cJSON_CreateNumber(r->ep_types[i]));
    }
}
static std::string ref_request(const ml_json_req_t *r) {
    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "Version", r->version);
    cJSON_AddStringToObject(root, "NodeKey", r->node_key);
    if (r->kind == ML_JSON_REGISTER) {
        if (r->followup[0]) {
            cJSON_AddStringToObject(root, "Followup", r->followup);
        } else if (r->auth_key && strlen(r->auth_key) > 0) {
            cJSON *auth = cJSON_CreateObject();
            cJSON_AddStringToObject(auth, "AuthKey", r->auth_key);
            cJSON_AddItemToObject(root, "Auth", auth);
        }
        ref_hostinfo(r, root);
        if (r->challenge) cJSON_AddStringToObject(root, "NodeKeyChallengeResponse", r->challenge);
    } else {
        cJSON_AddStringToObject(root, "DiscoKey", r->disco_key);
        if (r->kind == ML_JSON_STREAM) ref_hostinfo(r, root);
        cJSON_AddBoolToObject(root, "Stream", r->kind == ML_JSON_STREAM);
        cJSON_AddBoolToObject(root, "KeepAlive", true);
        if (r->kind == ML_JSON_ENDPOINTS) cJSON_AddBoolToObject(root, "OmitPeers", true);
        cJSON_AddStringToObject(root, "Compress", "");
        if (r->kind == ML_JSON_STREAM) cJSON_AddBoolToObject(root, "OmitPeers", r->omit_peers);
        if (r->kind != ML_JSON_STREAM) ref_hostinfo(r, root);
        if (r->kind != ML_JSON_STREAM) ref_endpoints_out(r, root);
    }
    char *s = cJSON_PrintUnformatted(root);
    std::string out(s);
    free(s);
    cJSON_Delete(root);
    return out;
}

static void compare_request() {
    static std::string keep[40];
    static const char *routes[12], *eps[6];
    static int types[6];
    int k = 0;
    auto txt = [&](std::string v) { keep[k] = v; return keep[k++].c_str(); };
    ml_json_req_t r = {};
    r.kind = (ml_json_req_kind_t)rn(4);
    r.version = rn(8) ? 131 : (int)rint_(-1e6, 1e6);
    r.node_key = txt("nodekey:" + hex(64));
    r.disco_key = txt("discokey:" + hex(64));
    r.followup = txt(rn(3) ? "" : "https://login.example/a/" + rtext(20));
    r.auth_key = rn(4) == 0 ? nullptr : txt(rn(3) ? "tskey-auth-" + rtext(30) : "");
    r.challenge = rn(2) ? txt("chalresp:" + hex(64)) : nullptr;
    r.omit_peers = rn(2);
    r.hostname = txt(rn(4) ? "stackchan-" + hex(4) : rtext(40));
    r.os = "linux";
    r.preferred_derp = (int)rint_(0, 999);
    r.mapping_varies = (int)rn(3) - 1;
    r.n_routes = rn(3) ? 0 : 1 + (int)rn(12);
    for (int i = 0; i < r.n_routes; i++) routes[i] = txt(rn(5) ? ip4() + "/24" : rn(2) ? "::/0" : rtext(12));
    r.routes = routes;
    r.n_eps = (int)rn(4);
    for (int i = 0; i < r.n_eps; i++) { eps[i] = txt(rendpoint()); types[i] = 1 + (int)rn(2); }
    r.eps = eps;
    r.ep_types = types;

    std::string want = ref_request(&r);
    int32_t n = ml_json_request(nullptr, 0, &r);
    CHECK(n == (int32_t)want.size(), "count %d %zu", n, want.size());
    static char buf[4096];
    memset(buf, '#', sizeof buf);
    int32_t m = ml_json_request(buf, want.size() + 1, &r);
    CHECK(m == (int32_t)want.size() && std::string(buf) == want && buf[want.size() + 1] == '#',
          "request\n  cJSON %s\n  jw    %s", want.c_str(), buf);
    memset(buf, '#', sizeof buf);   // 1 バイト足りなければ -1 で、置き場の外に書かない
    CHECK(ml_json_request(buf, want.size(), &r) == -1 && buf[want.size()] == '#', "short");
}

int main() {
    hand();
    for (int i = 0; i < 4000; i++) compare(gen_map());
    for (int i = 0; i < 4000; i++) compare_request();
    printf("ml_json: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
