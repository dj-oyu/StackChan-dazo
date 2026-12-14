// microlink（Tailscale）が受ける JSON の読み方（ml_json.h）。ml_coord.c v2.3.0 の cJSON で読む箇所と同じ結果を返す。
// 違うのは docs/jscan-spec.md 10.9 の段 1 に書いた点だけ（キーの大文字小文字、整数だけを読む、字の境目で切る）
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ml_json.h"
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR   // PC のテスト
#endif

static const js_val NONE = {0};

// 文字列を NUL 終わりで dst に写す（あふれたら字の境目で切る）。残りは 0 にする。文字列でなければ false で、dst はそのまま。
// cJSON の valuestring と同じく、途中に NUL があればそこまでの C の文字列として扱う
static bool copy(js_val v, char *dst, size_t cap) {
    if (js_str(v, dst, cap) < 0) return false;
    size_t n = strlen(dst);
    memset(dst + n, 0, cap - n);
    return true;
}

static int nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// ちょうど 64 桁の 16 進だけを鍵とみなす。ほかは key を 0 にして false（microlink の parse_key32）
static bool key32(const char *hex, uint8_t key[32]) {
    if (strlen(hex) == 64) {
        int i = 0;
        for (; i < 32; i++) {
            int hi = nibble(hex[2 * i]), lo = nibble(hex[2 * i + 1]);
            if (hi < 0 || lo < 0) break;
            key[i] = (uint8_t)(hi << 4 | lo);
        }
        if (i == 32) return true;
    }
    memset(key, 0, 32);
    return false;
}

// 文字列の鍵（prefix は省いてもよい）。文字列でなければ false で、*valid と key はそのまま
static bool key_of(js_val v, const char *prefix, bool *valid, uint8_t key[32]) {
    char buf[128];
    if (!copy(v, buf, sizeof buf)) return false;
    size_t p = strlen(prefix);
    *valid = key32(buf + (strncmp(buf, prefix, p) == 0 ? p : 0), key);
    return true;
}

// cJSON の valueint と同じく、int の範囲に丸めた整数。整数でなければ false
static bool int_of(js_val v, int64_t *out) {
    if (!js_int(v, out)) return false;
    if (*out > INT_MAX) *out = INT_MAX;
    if (*out < INT_MIN) *out = INT_MIN;
    return true;
}

// DERP の番号: num が正の整数ならそれ、でなければ legacy の文字列 "127.3.3.40:N"
static uint16_t derp_region(js_val num, js_val legacy) {
    int64_t n;
    if (int_of(num, &n) && n > 0) return (uint16_t)n;
    char buf[128];
    unsigned dr;
    if (copy(legacy, buf, sizeof buf) && sscanf(buf, "127.3.3.40:%u", &dr) == 1) return (uint16_t)dr;
    return 0;
}

js_val ml_json_peer_list(js_val root, bool *full) {
    js_val p = js_get(root, "Peers");
    bool f = js_type(p) == JS_ARR;
    if (!p.p) p = js_get(root, "PeersChanged");
    if (!p.p) {
        p = js_get(root, "peers");
        f = js_type(p) == JS_ARR;
    }
    *full = f && js_type(p) == JS_ARR;
    return js_type(p) == JS_ARR ? p : NONE;
}

void ml_json_addresses(js_val addresses, ml_json_ip6_fn ip6, uint32_t *ip4, bool *has6, uint8_t ip6_out[16]) {
    *ip4 = 0;
    *has6 = false;
    memset(ip6_out, 0, 16);
    char buf[128];
    js_iter it = js_iter_begin(addresses);
    js_val v;
    while (js_next(&it, NULL, &v)) {   // ":" を含み、"/" より前が直せる最初のもの
        if (!copy(v, buf, sizeof buf) || !strchr(buf, ':')) continue;
        size_t n = strcspn(buf, "/");
        if (n == 0 || n >= 48) continue;
        buf[n] = 0;
        uint8_t t[16];
        if (!ip6(buf, t)) continue;
        memcpy(ip6_out, t, 16);
        *has6 = true;
        break;
    }
    unsigned a, b, c, d;   // 1 つ目が "a.b.c.d" で始まれば IPv4
    if (copy(js_at(addresses, 0), buf, sizeof buf) && sscanf(buf, "%u.%u.%u.%u", &a, &b, &c, &d) == 4)
        *ip4 = (a << 24) | (b << 16) | (c << 8) | d;
}

// peer と patch で引くキー。並びは K_* の番号。patch は Name と Addresses を引かない
enum { K_ID, K_KEY, K_DISCO, K_ONLINE, K_DERPNUM, K_DERP, K_EP, K_NAME, K_ADDR, K_N };
static const char *const s_peer_names[K_N] = {"ID", "Key", "DiscoKey", "Online", "HomeDERP", "DERP", "Endpoints", "Name", "Addresses"};
static const char *const s_patch_names[K_ADDR - 1] = {"NodeID", "Key", "DiscoKey", "Online", "DERPRegion", "DERP", "Endpoints"};
// [0] peer、[1] patch。初めて使うときに作る（同じ中身を書くだけなので、競っても壊れない）。
// 約 2 KB あるので、内蔵 RAM ではなく PSRAM に置く
EXT_RAM_BSS_ATTR static js_keys s_keys[2];
static bool s_keys_ready;

void ml_json_peer(js_val peer, bool patch, ml_json_ip6_fn ip6, ml_json_peer_t *out) {
    memset(out, 0, sizeof *out);
    if (!s_keys_ready) {
        js_keys_init(&s_keys[0], s_peer_names, K_N);
        js_keys_init(&s_keys[1], s_patch_names, K_ADDR - 1);
        s_keys_ready = true;
    }
    js_val v[K_N] = {{0}};
    js_get_keys(peer, &s_keys[patch], v);

    out->has_id = js_int(v[K_ID], &out->id);
    if (!patch && copy(v[K_NAME], out->name, sizeof out->name)) {   // FQDN の末尾の "." を落とす
        size_t n = strlen(out->name);
        if (n > 0 && out->name[n - 1] == '.') out->name[n - 1] = 0;
    }
    out->has_key = key_of(v[K_KEY], "nodekey:", &out->key_valid, out->key);
    key_of(v[K_DISCO], "discokey:", &out->disco_valid, out->disco);
    if (!patch) ml_json_addresses(v[K_ADDR], ip6, &out->vpn_ip, &out->has_ip6, out->ip6);
    if (!patch || v[K_ONLINE].p) {   // peer は「なければオフライン」、patch は「なければ変わらない」
        out->online = js_is_true(v[K_ONLINE]);
        out->online_valid = true;
    }
    out->derp_region = derp_region(v[K_DERPNUM], v[K_DERP]);

    char buf[128];
    js_iter it = js_iter_begin(v[K_EP]);
    js_val e;
    while (out->n_ep < ML_JSON_MAX_EP && js_next(&it, NULL, &e)) {   // "a.b.c.d:port" だけ（IPv6 は飛ばす）
        unsigned a, b, c, d, port;
        if (copy(e, buf, sizeof buf) && sscanf(buf, "%u.%u.%u.%u:%u", &a, &b, &c, &d, &port) == 5) {
            out->ep[out->n_ep].ip = (a << 24) | (b << 16) | (c << 8) | d;
            out->ep[out->n_ep].port = (uint16_t)port;
            out->n_ep++;
        }
    }
}

ml_json_rm_t ml_json_removed(js_val item, int64_t *id, uint8_t key[32]) {
    if (js_int(item, id)) return ML_JSON_RM_ID;
    bool valid;
    if (!key_of(item, "nodekey:", &valid, key)) return ML_JSON_RM_SKIP;
    return valid ? ML_JSON_RM_KEY : ML_JSON_RM_BADKEY;
}

static bool leap(int y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }

void ml_json_self(js_val node, ml_json_ip6_fn ip6, ml_json_self_t *out) {
    memset(out, 0, sizeof *out);
    ml_json_addresses(js_get(node, "Addresses"), ip6, &out->vpn_ip, &out->has_ip6, out->ip6);

    char buf[128];
    int64_t n;
    if (int_of(js_get(node, "HomeDERP"), &n) && n > 0) {
        out->home_derp = (uint16_t)n;
    } else if (copy(js_get(node, "DERP"), buf, sizeof buf)) {   // 古い形: 最後の ":" の後ろが地域の番号
        const char *colon = strrchr(buf, ':');
        int region = colon ? atoi(colon + 1) : 0;
        if (region > 0) out->home_derp = (uint16_t)region;
    }

    int yr, mo, dy, hr, mn, sc;   // KeyExpiry "YYYY-MM-DDTHH:MM:SSZ" を 1970 年からの秒に（うるう秒なし）
    if (copy(js_get(node, "KeyExpiry"), buf, sizeof buf) &&
        sscanf(buf, "%d-%d-%dT%d:%d:%d", &yr, &mo, &dy, &hr, &mn, &sc) >= 6 &&
        yr >= 1970 && yr <= 2200 && mo >= 1 && mo <= 12 && dy >= 1 && dy <= 31 &&
        hr >= 0 && hr <= 23 && mn >= 0 && mn <= 59 && sc >= 0 && sc <= 60) {
        static const int mdays[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        int64_t days = dy - 1;
        for (int y = 1970; y < yr; y++) days += leap(y) ? 366 : 365;
        for (int m = 1; m < mo; m++) days += mdays[m] + (m == 2 && leap(yr));
        out->has_expiry = true;
        out->expiry = days * 86400 + hr * 3600 + mn * 60 + sc;
    }
    out->expired = js_is_true(js_get(node, "Expired"));
}

// 空でない文字列なら v、ほかは「ない」
static js_val nonempty(js_val v) {
    char b[8];   // 1 字目（4 バイトまで）が切られない長さ
    return js_str(v, b, sizeof b) > 0 && b[0] ? v : NONE;
}

void ml_json_register(js_val root, ml_json_register_t *out) {
    memset(out, 0, sizeof *out);
    out->error = nonempty(js_get(root, "Error"));
    js_type_t a = js_type(js_get(root, "MachineAuthorized"));
    out->authorized = a == JS_TRUE ? 1 : a == JS_FALSE ? 0 : -1;
    out->auth_url = nonempty(js_get(root, "AuthURL"));
    out->node = js_get(root, "Node");
}

int ml_json_challenge(js_val root, uint8_t key[32]) {
    char buf[128];
    if (!copy(js_get(root, "nodeKeyChallenge"), buf, sizeof buf) || strncmp(buf, "chalpub:", 8) != 0) return 0;
    return key32(buf + 8, key) ? 1 : -1;
}

static uint16_t u16_of(js_val v) {   // cJSON の (uint16_t)valuedouble。整数でなければ 0
    int64_t n;
    return js_int(v, &n) ? (uint16_t)n : 0;
}

int ml_json_derp(js_val root, ml_json_derp_region_t *out, int max) {
    js_val regions = js_get(js_get(root, "DERPMap"), "Regions");
    if (!regions.p) return -1;
    int count = 0;
    js_iter it = js_iter_begin(regions);   // Regions は地域の番号をキーにしたオブジェクト（配列でも読む）
    js_val rv;
    while (count < max && js_next(&it, NULL, &rv)) {
        ml_json_derp_region_t *r = &out[count++];
        memset(r, 0, sizeof *r);
        r->region_id = u16_of(js_get(rv, "RegionID"));
        copy(js_get(rv, "RegionCode"), r->code, sizeof r->code);
        r->avoid = js_is_true(js_get(rv, "Avoid"));
        js_iter in = js_iter_begin(js_get(rv, "Nodes"));
        js_val nv;
        while (r->node_count < ML_JSON_MAX_DERP_NODES && js_next(&in, NULL, &nv)) {
            ml_json_derp_node_t *n = &r->nodes[r->node_count++];
            memset(n, 0, sizeof *n);
            copy(js_get(nv, "HostName"), n->hostname, sizeof n->hostname);
            copy(js_get(nv, "IPv4"), n->ipv4, sizeof n->ipv4);
            copy(js_get(nv, "IPv6"), n->ipv6, sizeof n->ipv6);
            n->stun_port = u16_of(js_get(nv, "STUNPort"));
            n->derp_port = u16_of(js_get(nv, "DERPPort"));
            n->stun_only = js_is_true(js_get(nv, "STUNOnly"));
        }
    }
    return count;
}

// ---- 書く ----

static void kstr(jw *w, const char *k, const char *v) { jw_key(w, k); jw_str(w, v); }
static void kbool(jw *w, const char *k, bool v) { jw_key(w, k); jw_bool(w, v); }

static void hostinfo(jw *w, const ml_json_req_t *r) {
    jw_key(w, "Hostinfo");
    jw_obj(w);
    kstr(w, "Hostname", r->hostname);
    kstr(w, "OS", r->os);
    kstr(w, "OSVersion", "ESP-IDF");
    kstr(w, "GoArch", "arm");
    jw_key(w, "NetInfo");   // PreferredDERP から、ほかの peer に見せるホームの DERP が決まる
    jw_obj(w);
    jw_key(w, "PreferredDERP");
    jw_int(w, r->preferred_derp);
    if (r->mapping_varies >= 0) kbool(w, "MappingVariesByDestIP", r->mapping_varies);
    jw_obj_end(w);
    if (r->n_routes > 0) {
        jw_key(w, "RoutableIPs");
        jw_arr(w);
        for (int i = 0; i < r->n_routes; i++) jw_str(w, r->routes[i]);
        jw_arr_end(w);
    }
    jw_obj_end(w);
}

static void endpoints(jw *w, const ml_json_req_t *r) {
    jw_key(w, "Endpoints");
    jw_arr(w);
    for (int i = 0; i < r->n_eps; i++) jw_str(w, r->eps[i]);
    jw_arr_end(w);
    jw_key(w, "EndpointTypes");
    jw_arr(w);
    for (int i = 0; i < r->n_eps; i++) jw_int(w, r->ep_types[i]);
    jw_arr_end(w);
}

int32_t ml_json_request(char *buf, size_t cap, const ml_json_req_t *r) {
    jw w;
    jw_init(&w, buf, cap);
    jw_obj(&w);
    jw_key(&w, "Version");
    jw_int(&w, r->version);
    kstr(&w, "NodeKey", r->node_key);
    if (r->kind == ML_JSON_REGISTER) {
        if (r->followup && r->followup[0]) {   // ログインの途中なら、終わるまで返事を待ってもらう
            kstr(&w, "Followup", r->followup);
        } else if (r->auth_key && r->auth_key[0]) {
            jw_key(&w, "Auth");
            jw_obj(&w);
            kstr(&w, "AuthKey", r->auth_key);
            jw_obj_end(&w);
        }
        hostinfo(&w, r);
        if (r->challenge) kstr(&w, "NodeKeyChallengeResponse", r->challenge);
    } else {
        bool stream = r->kind == ML_JSON_STREAM;
        kstr(&w, "DiscoKey", r->disco_key);
        if (stream) hostinfo(&w, r);
        kbool(&w, "Stream", stream);
        kbool(&w, "KeepAlive", true);
        if (r->kind == ML_JSON_ENDPOINTS) kbool(&w, "OmitPeers", true);
        kstr(&w, "Compress", "");   // 圧縮しない
        if (stream) {
            kbool(&w, "OmitPeers", r->omit_peers);
        } else {
            hostinfo(&w, r);
            endpoints(&w, r);
        }
    }
    jw_obj_end(&w);
    return jw_end(&w);
}
