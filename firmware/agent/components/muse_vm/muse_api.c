#include "muse_api.h"
#include <stdio.h>
#include <string.h>
#include "jscan.h"

static bool text(js_val v, char *out, size_t cap) {   // 空でなく、切らずに収まる文字列だけ
    const int32_t n = js_str(v, out, cap);
    return n > 0 && (size_t)n < cap;
}

static js_val url(js_val vm) {
    const js_val u = js_get(vm, "vm_ws_url");
    return js_type(u) == JS_STR ? u : js_get(vm, "vm_url");
}

// VM の ID。vm_id がなければ、URL のホスト名の最初の部分
static void vm_id(js_val vm, char out[MUSE_VM_ID_MAX + 1]) {
    out[0] = '\0';
    const js_val id = js_get(vm, "vm_id");
    if (js_type(id) == JS_STR && id.n > 2) {
        if (!text(id, out, MUSE_VM_ID_MAX + 1)) out[0] = '\0';
        return;
    }
    char u[256];
    js_str(url(vm), u, sizeof u);
    const char *host = strstr(u, "://");
    if (!host) return;
    host += 3;
    const size_t n = strspn(host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-");
    if (n && n <= MUSE_VM_ID_MAX && host[n] == '.') memcpy(out, host, n), out[n] = '\0';
}

int muse_pick_vm(const char *body, size_t n, const char *preferred, muse_vm_t *out) {
    memset(out, 0, sizeof *out);
    const js_val list = js_get(js_parse(body, n), "vm_list");
    if (js_type(list) != JS_ARR) return -1;
    js_val vm, pick = {0};
    int count = 0, rank = 0;   // rank: 1 最初、2 default、3 ペアリングのときに見ていたもの
    for (js_iter it = js_iter_begin(list); js_next(&it, NULL, &vm);) {
        if (js_type(js_get(vm, "vm_auth_token")) != JS_STR || js_type(url(vm)) != JS_STR) continue;
        count++;
        char id[MUSE_VM_ID_MAX + 1];
        vm_id(vm, id);
        const int r = id[0] && preferred && strcmp(id, preferred) == 0 ? 3 : js_is_true(js_get(vm, "default")) ? 2 : 1;
        if (r > rank) rank = r, pick = vm;
    }
    if (!count) return 0;
    vm_id(pick, out->id);
    if (!text(js_get(pick, "vm_auth_token"), out->token, sizeof out->token)) return -1;
    return count;
}

bool muse_refresh_auth(char *out, size_t cap, const char *refresh) {
    const char *raw = strrchr(refresh, ':');
    raw = raw ? raw + 1 : refresh;
    const int n = snprintf(out, cap, "Bearer hatch_refresh:%s", raw);
    return *raw && n > 0 && (size_t)n < cap;
}

bool muse_refresh_body(char *out, size_t cap, const char *node_id, const char *sdk_token) {
    jw w;
    jw_init(&w, out, cap);
    jw_obj(&w);
    jw_key(&w, "device_id"), jw_str(&w, node_id);
    if (sdk_token[0]) jw_key(&w, "sdk_token"), jw_str(&w, sdk_token);
    jw_obj_end(&w);
    return jw_end(&w) > 0 && node_id[0];
}

bool muse_wake_body(char *out, size_t cap, const char *id) {
    jw w;
    jw_init(&w, out, cap);
    jw_obj(&w);
    jw_key(&w, "vm_id"), jw_str(&w, id);
    jw_obj_end(&w);
    return jw_end(&w) > 0;
}

static bool plain(const char *s) {   // HTTP のヘッダーと JSON に、そのまま入れられる字だけ
    for (; *s; s++)
        if (*s < 0x20 || *s > 0x7e || *s == '"' || *s == '\\') return false;
    return true;
}

bool muse_read_pair(const char *body, size_t n, muse_pair_t *out) {
    const js_val root = js_parse(body, n);
    return text(js_get(root, "access_token"), out->access, sizeof out->access) && text(js_get(root, "refresh_token"), out->refresh, sizeof out->refresh) &&
           plain(out->access) && plain(out->refresh);
}
