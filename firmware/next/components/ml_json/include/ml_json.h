// microlink（Tailscale）が受ける JSON の読み方。cJSON の代わりに jscan で読み、確保をしない。
// JSON をたどるところと、文字列を数や鍵に直すところを、ESP-IDF に依存しない形でここに置く（docs/jscan-spec.md 10.9）。
// microlink の ml_coord.c（patches/microlink.patch）から呼ぶ。PC のテストは test/host/ml_json_test.cpp
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "jscan.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ML_JSON_MAX_EP 8           // microlink の ML_MAX_ENDPOINTS
#define ML_JSON_MAX_DERP_NODES 4   // microlink の ML_MAX_DERP_NODES

// "fd7a:…:1"（/ より前）を 16 バイトに直す。直せなければ false。実機は lwIP の ip6addr_aton
typedef bool (*ml_json_ip6_fn)(const char *text, uint8_t out[16]);

// MapResponse の peer の一覧。Peers、PeersChanged、peers の順に引き、配列のときだけ返す（ほかは「ない」）。
// *full は Peers（または peers）が配列のとき（全部の一覧。PeersChanged は差分）
js_val ml_json_peer_list(js_val root, bool *full);

// Addresses の 1 つ目の IPv4（"100.64.1.2/32"）と、":" を含み ip6 で直せる最初の IPv6
void ml_json_addresses(js_val addresses, ml_json_ip6_fn ip6, uint32_t *ip4, bool *has6, uint8_t ip6_out[16]);

typedef struct {
    bool has_id;            // ID（peer）・NodeID（patch）が整数
    int64_t id;
    char name[64];          // Name。末尾の "." を落とす。なければ ""
    bool has_key;           // Key が文字列（"nodekey:" は省いてもよい）
    bool key_valid;         // それが 64 桁の 16 進。だめなら key は 0
    uint8_t key[32];
    bool disco_valid;       // DiscoKey（"discokey:"）が 64 桁の 16 進
    uint8_t disco[32];
    uint32_t vpn_ip;        // Addresses から。なければ 0
    bool has_ip6;
    uint8_t ip6[16];
    bool online;            // Online が true
    bool online_valid;      // peer はいつも true。patch は Online があるときだけ
    uint16_t derp_region;   // HomeDERP（patch は DERPRegion）が正の整数か、DERP が "127.3.3.40:N"。なければ 0
    int n_ep;
    struct { uint32_t ip; uint16_t port; } ep[ML_JSON_MAX_EP];   // Endpoints のうち "a.b.c.d:port" のもの
} ml_json_peer_t;

// peer（patch が false）か PeersChangedPatch の 1 つ（true）を読む
void ml_json_peer(js_val peer, bool patch, ml_json_ip6_fn ip6, ml_json_peer_t *out);

typedef enum {
    ML_JSON_RM_SKIP,     // 整数でも文字列でもない
    ML_JSON_RM_ID,       // NodeID（*id）
    ML_JSON_RM_KEY,      // "nodekey:…"（key）
    ML_JSON_RM_BADKEY,   // 文字列だが 64 桁の 16 進でない
} ml_json_rm_t;
ml_json_rm_t ml_json_removed(js_val item, int64_t *id, uint8_t key[32]);   // PeersRemoved の 1 つ

typedef struct {
    uint32_t vpn_ip;        // Addresses から。なければ 0
    bool has_ip6;
    uint8_t ip6[16];
    uint16_t home_derp;     // HomeDERP が正の整数か、DERP の最後の ":" の後ろが正の数。なければ 0
    bool has_expiry;        // KeyExpiry が "YYYY-MM-DDTHH:MM:SS…" で、範囲に収まる
    int64_t expiry;         // その 1970 年からの秒（うるう秒なし）
    bool expired;           // Expired が true
} ml_json_self_t;
void ml_json_self(js_val node, ml_json_ip6_fn ip6, ml_json_self_t *out);   // MapResponse と登録の返事の Node

typedef struct {
    js_val error;           // Error が空でない文字列のとき。ほかは「ない」
    int authorized;         // MachineAuthorized: 1 は true、0 は false、-1 はどちらでもない
    js_val auth_url;        // AuthURL が空でない文字列のとき。ほかは「ない」
    js_val node;            // Node
} ml_json_register_t;
void ml_json_register(js_val root, ml_json_register_t *out);   // 登録（/machine/register）の返事

// EarlyNoise の nodeKeyChallenge。"chalpub:" の鍵なら 1、その形で 16 進がだめなら -1（key は 0）、ほかは 0
int ml_json_challenge(js_val root, uint8_t key[32]);

// DERP の地域とノード。microlink の ml_derp_node_t・ml_derp_region_t は、パッチでこの別名にする
typedef struct {
    char hostname[64];
    char ipv4[16];
    char ipv6[46];
    uint16_t stun_port;     // 0 は既定の 3478
    uint16_t derp_port;     // 0 は既定の 443
    bool stun_only;
} ml_json_derp_node_t;

typedef struct {
    uint16_t region_id;
    char code[8];
    ml_json_derp_node_t nodes[ML_JSON_MAX_DERP_NODES];
    uint8_t node_count;
    bool avoid;
} ml_json_derp_region_t;

// DERPMap.Regions（キーごとのオブジェクト）を out[0..max) に読み、地域の数を返す。
// DERPMap か Regions がなければ -1（今の地域を残す）
int ml_json_derp(js_val root, ml_json_derp_region_t *out, int max);

// ---- 書く（docs/jscan-spec.md 10.9 の段 2）----

typedef enum {
    ML_JSON_REGISTER,    // RegisterRequest（/machine/register）
    ML_JSON_MAP,         // 最初の MapRequest（Stream=false）
    ML_JSON_STREAM,      // long poll の MapRequest（Stream=true）
    ML_JSON_ENDPOINTS,   // 場所の知らせの MapRequest（Stream=false、OmitPeers=true）
} ml_json_req_kind_t;

typedef struct {
    ml_json_req_kind_t kind;
    int version;                 // ML_CTRL_PROTOCOL_VER
    const char *node_key;        // "nodekey:…"
    const char *disco_key;       // "discokey:…"（REGISTER 以外）
    const char *followup;        // REGISTER: 空でなければ Followup
    const char *auth_key;        // REGISTER: Followup がなく、空でなければ Auth.AuthKey
    const char *challenge;       // REGISTER: "chalresp:…"。NULL なら書かない
    bool omit_peers;             // STREAM
    const char *hostname;        // Hostinfo.Hostname
    const char *os;              // Hostinfo.OS
    int preferred_derp;          // Hostinfo.NetInfo.PreferredDERP
    int mapping_varies;          // Hostinfo.NetInfo.MappingVariesByDestIP: 1・0。-1 なら書かない
    const char *const *routes;   // Hostinfo.RoutableIPs。n_routes が 0 なら書かない
    int n_routes;
    const char *const *eps;      // MAP・ENDPOINTS: Endpoints（空でも書く）
    const int *ep_types;         // EndpointTypes（eps と同じ数）
    int n_eps;
} ml_json_req_t;

// 本文を buf に書き、NUL を足して長さを返す。buf が NULL なら長さだけ。足りなければ -1
int32_t ml_json_request(char *buf, size_t cap, const ml_json_req_t *r);

#ifdef __cplusplus
}
#endif
