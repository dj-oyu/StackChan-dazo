// Muse の VM とつながり続ける。API（HTTPS）で VM を探し、TLS の上の Noise のトンネルで命令を待つ。
// 受け答えは components/muse_vm、トンネルは Muse Gadget SDK の mgl_run。どれもこのタスク 1 つで動く
#include <atomic>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "mbedtls/platform_util.h"
#include "mg_link_session.h"
#include "esp_rom_crc.h"
#include "muse_api.h"
#include "muse_clip.h"
#include "muse_control.h"
#include "muse_pair.h"
#include "net/net.h"
#include "nvs.h"
#include "secure_random.h"

static const char *TAG = "muse";
static constexpr int kIoMs = 15000, kBody = 32 * 1024;
static constexpr size_t kOutQ = 24 * 1024, kInQ = 32 * 1024;

struct Work {   // PSRAM に 1 つ。鍵が入るので、ログに出さない
    muse_control_t control;
    mglc_t carrier;
    mgl_state_t state;
    muse_vm_t vm;
    muse_pair_t pair;         // 今の組。新しくしたら、NVS にも入れる
    const char *part[MUSE_SET_PARTS];
    char sdk[256];
    char auth[MUSE_REFRESH_MAX + 64], request[512], body[kBody];
    uint8_t out[kOutQ], in[kInQ];
};
static Work *s_w;
static void (*s_state)(char *json, size_t n);

static uint32_t now_ms() { return (uint32_t)(esp_timer_get_time() / 1000); }

// ---------- 命令 ----------

static const char *guide(js_val, jw *out) {
    jw_obj(out);
    jw_key(out, "format"), jw_str(out, "markdown");
    jw_key(out, "guide"), jw_str(out,
        "# StackChan on ESP-Mosaico\n\nA desk companion with a small screen, a speaker, a microphone and a face. It runs its own assistant and "
        "keeps its own conversation; Muse is a guest on it.\n\n- `stackchan.status` reads what it is doing now. It changes nothing.\n");
    jw_obj_end(out);
    return nullptr;
}

static const char *status(js_val, jw *out) {
    char json[256];
    s_state(json, sizeof json);
    jw_raw(out, json, strlen(json));
    return nullptr;
}

static const muse_cmd_t kCmds[] = {
    {"device.guide", "What this device is and how to use it.", nullptr, nullptr, guide},
    {"stackchan.status", "Read the device's mode, network state and free internal memory in bytes. Changes nothing.", nullptr, nullptr, status},
};
static muse_identity_t s_id = {nullptr, "StackChan", "stackchan", "stackchan-esp-mosaico", "StackChan on ESP-Mosaico", kCmds, sizeof kCmds / sizeof *kCmds};

// ---------- アバターの動画を PC に渡す ----------

static muse_clip_t *s_clip;               // PSRAM。s_clip_busy の間は Muse のタスクだけが触る
static std::atomic<bool> s_clip_busy;     // コンソールが頼むと true、Muse のタスクが終えると false

static void clip_step() {
    if (!s_clip_busy || !muse_clip_step(s_clip, &s_w->control, now_ms())) return;
    const muse_clip_t &c = *s_clip;
    if (c.stage == MUSE_CLIP_FAILED) printf("\nclip: failed %s (HTTP %d) %s\n", c.why, c.status, c.names);
    else if (!c.kind[0]) printf("\nclip: names %s\n", c.names);
    else printf("\nclip: ready %u %08lx\n", (unsigned)c.len, (unsigned long)esp_rom_crc32_le(0, c.file, c.len));
    fflush(stdout);
    s_clip_busy = false;
}

// 2048 バイトを 16 行で。行が欠けたら、PC が同じ位置をもう一度頼む
static void clip_part(size_t at) {
    constexpr size_t kPart = 2048, kRow = 128;
    if (!s_clip || s_clip->stage != MUSE_CLIP_READY || at >= s_clip->len) {
        printf("\nclip: bad part\n");
        fflush(stdout);
        return;
    }
    const uint8_t *d = s_clip->file + at;
    const size_t n = s_clip->len - at < kPart ? s_clip->len - at : kPart;
    for (size_t i = 0; i < n; i += kRow) {
        char row[2 * kRow + 1];
        size_t p = 0;
        for (size_t j = i; j < n && j < i + kRow; j++) p += snprintf(row + p, sizeof row - p, "%02x", d[j]);
        printf("clip: %06x %s\n", (unsigned)(at + i), row);
        fflush(stdout);
        vTaskDelay(pdMS_TO_TICKS(2) + 1);
    }
    printf("clip: part %06x %u %08lx\n", (unsigned)at, (unsigned)n, (unsigned long)esp_rom_crc32_le(0, d, n));
    fflush(stdout);
}

bool muse_clip_command(const char *line) {
    char kind[32] = "", tone[8] = "";
    unsigned at = 0;
    const bool list = !strcmp(line, "muse clips"), drop = !strcmp(line, "muse drop"), part = sscanf(line, "muse part %u", &at) == 1;
    if (!list && !drop && !part && sscanf(line, "muse clip %31s %7s", kind, tone) < 1) return false;
    const char *bad = !s_w ? "not paired" : s_clip_busy ? "busy" : nullptr;
    if (!bad && part) return clip_part(at), true;
    if (!bad) {
        if (s_clip) heap_caps_free(s_clip->file);
        heap_caps_free(s_clip);
        s_clip = nullptr;
        if (!drop) {
            s_clip = (muse_clip_t *)heap_caps_calloc(1, sizeof *s_clip, MALLOC_CAP_SPIRAM);
            if (s_clip) s_clip->file = (uint8_t *)heap_caps_aligned_alloc(16, MUSE_CLIP_MAX, MALLOC_CAP_SPIRAM);
            if (!s_clip || !s_clip->file) {
                heap_caps_free(s_clip);
                s_clip = nullptr;
                bad = "no memory";
            } else {
                strcpy(s_clip->kind, kind);
                s_clip->light = !strcmp(tone, "light");
            }
        }
    }
    printf("\nclip: %s\n", bad ? bad : drop ? "dropped" : "asked");
    fflush(stdout);
    if (!bad && !drop) s_clip_busy = true;   // ここから先、s_clip は Muse のタスクのもの
    return true;
}

// ---------- API ----------

// 1 回頼む。返すのは HTTP の状態（届かなければ 0）。本文は s_w->body（長すぎれば 0 にする）。転送にはついていかない（鍵をよそへ渡さない）
static int api(const char *path, const char *auth, const char *post, int *len) {
    const char *base = s_w->part[MUSE_SET_API][0] ? s_w->part[MUSE_SET_API] : "https://api.muse.ai";
    char url[320];
    if (snprintf(url, sizeof url, "%s%s", base, path) >= (int)sizeof url) return 0;
    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.method = post ? HTTP_METHOD_POST : HTTP_METHOD_GET;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.timeout_ms = kIoMs;
    cfg.buffer_size = cfg.buffer_size_tx = 4096;
    cfg.disable_auto_redirect = true;
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    if (!h) return 0;
    const int n = post ? (int)strlen(post) : 0;
    int status = 0, got = 0, r = 0;
    bool ok = esp_http_client_set_header(h, "Authorization", auth) == ESP_OK && esp_http_client_set_header(h, "X-API-Version", "1.0.0") == ESP_OK;
    if (ok && post) ok = esp_http_client_set_header(h, "Content-Type", "application/json") == ESP_OK;
    if (ok && esp_http_client_open(h, n) == ESP_OK && (!n || esp_http_client_write(h, post, n) == n) && esp_http_client_fetch_headers(h) >= 0) {
        status = esp_http_client_get_status_code(h);
        while (got < kBody && (r = esp_http_client_read(h, s_w->body + got, kBody - got)) > 0) got += r;
        if (status == 200 && (r < 0 || got == kBody || !esp_http_client_is_complete_data_received(h))) status = 0;
    }
    esp_http_client_cleanup(h);
    if (len) *len = got;
    if (status != 200) ESP_LOGW(TAG, "%s: HTTP %d", path, status);
    return status;
}

// NVS への書き込みは flash を止めるので、スタックが内蔵 RAM のタスクで行う
static void store(void *caller) {
    if (!muse_set_save(s_w->part)) ESP_LOGE(TAG, "新しい鍵を保存できない。次の起動では、ペアリングし直しが要るかもしれない");
    xTaskNotifyGive((TaskHandle_t)caller);
    vTaskDelete(nullptr);
}

enum Refresh { NEW_PAIR, LATER, DEAD };

static Refresh refresh() {
    static uint32_t next;   // 続けて頼まない: 普段は 1 分、断られたら 10 分あける
    static bool gated;
    Work &w = *s_w;
    if (gated && (int32_t)(now_ms() - next) < 0) return LATER;
    gated = true, next = now_ms() + 60 * 1000;
    if (!muse_refresh_auth(w.auth, sizeof w.auth, w.pair.refresh) || !muse_refresh_body(w.request, sizeof w.request, w.part[MUSE_SET_NODE], w.sdk)) return LATER;
    int n = 0;
    const int st = api("/device_token/refresh", w.auth, w.request, &n);
    mbedtls_platform_zeroize(w.request, sizeof w.request);
    static EXT_RAM_BSS_ATTR muse_pair_t fresh;
    Refresh r = LATER;
    if (st == 200 && muse_read_pair(w.body, (size_t)n, &fresh)) {
        w.pair = fresh;
        if (xTaskCreate(store, "muse_nvs", 4096, xTaskGetCurrentTaskHandle(), 5, nullptr) == pdPASS) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        else ESP_LOGE(TAG, "新しい鍵を保存するタスクを作れない");
        ESP_LOGI(TAG, "鍵を新しくした");
        r = NEW_PAIR;
    } else if (st == 401) {
        r = DEAD;
    } else if (st == 403) {
        next = now_ms() + 10 * 60 * 1000;
    }
    mbedtls_platform_zeroize(&fresh, sizeof fresh);
    mbedtls_platform_zeroize(w.body, sizeof w.body);
    return r;
}

static void wake() {   // 眠っている VM を起こす。1 分に 1 回まで
    static uint32_t last;
    static bool once;
    Work &w = *s_w;
    if (once && now_ms() - last < 60 * 1000) return;
    once = true, last = now_ms();
    if (!muse_wake_body(w.request, sizeof w.request, w.vm.id)) return;
    snprintf(w.auth, sizeof w.auth, "Bearer %s", w.pair.access);
    api("/vm/wake", w.auth, w.request, nullptr);
}

// ---------- トンネル ----------

static int tls_wait(esp_tls_t *tls, bool write, uint32_t ms) {
    int fd = -1;
    if (esp_tls_get_conn_sockfd(tls, &fd) != ESP_OK || fd < 0) return -1;
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    timeval tv = {(time_t)(ms / 1000), (suseconds_t)(ms % 1000 * 1000)};
    return select(fd + 1, write ? nullptr : &set, write ? &set : nullptr, nullptr, &tv);
}

static int tls_write(void *ctx, const uint8_t *p, size_t n) {
    const uint32_t from = now_ms();
    while (n) {
        const ssize_t k = esp_tls_conn_write((esp_tls_t *)ctx, p, n);
        if (k > 0) { p += k, n -= (size_t)k; continue; }
        if (k != ESP_TLS_ERR_SSL_WANT_READ && k != ESP_TLS_ERR_SSL_WANT_WRITE) return -1;
        if (now_ms() - from > (uint32_t)kIoMs || tls_wait((esp_tls_t *)ctx, k == ESP_TLS_ERR_SSL_WANT_WRITE, 1000) < 0) return -1;
    }
    return 0;
}

static int tls_read(void *ctx, uint8_t *p, size_t cap, uint32_t ms) {
    esp_tls_t *tls = (esp_tls_t *)ctx;
    // 届けばすぐ起きるので、つながっている間は長く待つ（mgl_run は 50 ms ごとに回ろうとする）
    if (s_w->state.phase == MGL_PH_UP) ms = 1000;
    for (int turn = 0; turn < 2; turn++) {
        const ssize_t k = esp_tls_conn_read(tls, p, cap);
        if (k > 0) return (int)k;
        if (k != ESP_TLS_ERR_SSL_WANT_READ && k != ESP_TLS_ERR_SSL_WANT_WRITE) return -1;
        if (turn) break;
        const int r = tls_wait(tls, k == ESP_TLS_ERR_SSL_WANT_WRITE, ms);
        if (r <= 0) return r;
    }
    return 0;
}

static void link_log(int level, const char *line) {
    if (level) ESP_LOGW(TAG, "%s", line);   // 0 には、つなぐ先の名前が入る
}

static mgl_result session() {
    Work &w = *s_w;
    char host[64];
    uint16_t port;
    const char *set = w.part[MUSE_SET_NOISE];
    if (mgl_host_parse(set[0] ? set : MGL_DEFAULT_NOISE_HOST, host, sizeof host, &port) != 0) return MGL_FAILED;
    esp_tls_cfg_t cfg = {};
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.timeout_ms = kIoMs;
    esp_tls_t *tls = esp_tls_init();
    int fd = -1;
    if (!tls || esp_tls_conn_new_sync(host, (int)strlen(host), port, &cfg, tls) != 1 || esp_tls_get_conn_sockfd(tls, &fd) != ESP_OK) {
        ESP_LOGW(TAG, "VM の入り口に TLS でつなげない");
        if (tls) esp_tls_conn_destroy(tls);
        return MGL_FAILED;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    mgl_io_t io = {};
    io.ctx = tls;
    io.write = tls_write;
    io.read = tls_read;
    io.now_ms = now_ms;
    io.random = [](uint8_t *o, size_t n) { return secure_random(o, n) ? 0 : -1; };
    io.alloc = [](size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); };
    io.release = heap_caps_free;
    io.log = link_log;
    io.stop = [](void *) { muse_control_step(&s_w->control, now_ms()); clip_step(); return false; };   // mgl_run が 1 周ごとに呼ぶ
    io.sleep_ms = [](uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms) + 1); };
    mgl_params_t p = {};
    p.host = host;
    p.vm_id = w.vm.id;
    p.vm_token = w.vm.token;
    p.carrier = &w.carrier;
    p.keepalive_ms = 60 * 1000;
    p.rx_timeout_ms = 150 * 1000;
    p.io_timeout_ms = kIoMs;
    const mgl_result r = mgl_run(&io, &p, &w.state);
    muse_control_step(&w.control, now_ms());   // 終わったことを伝える
    clip_step();
    esp_tls_conn_destroy(tls);
    return r;
}

// VM を探してつなぎ、切れるまで続ける
enum Try { ENDED, FAILED, REFUSED, GIVE_UP };

static Try attempt() {
    Work &w = *s_w;
    snprintf(w.auth, sizeof w.auth, "Bearer %s", w.pair.access);
    int n = 0;
    const int st = api("/fetch_vms", w.auth, nullptr, &n);
    if (st == 401 || st == 403) {
        const Refresh r = refresh();
        return r == NEW_PAIR ? ENDED : r == DEAD ? GIVE_UP : REFUSED;
    }
    if (st != 200) return FAILED;
    const int vms = muse_pick_vm(w.body, (size_t)n, w.part[MUSE_SET_VM], &w.vm);
    mbedtls_platform_zeroize(w.body, sizeof w.body);
    if (vms <= 0 || !w.vm.id[0]) {
        ESP_LOGW(TAG, "つなげる VM がない（%d）", vms);
        return vms == 0 ? REFUSED : FAILED;
    }
    const mgl_result r = session();
    mbedtls_platform_zeroize(w.vm.token, sizeof w.vm.token);
    if (w.control.link == MUSE_LINK_UNPAIRED) return GIVE_UP;
    if (w.state.upgrade_status >= 502 && w.state.upgrade_status <= 504) wake();
    return r == MGL_AUTH_REFUSED ? REFUSED : r == MGL_FAILED ? FAILED : ENDED;
}

static void task(void *) {
    uint32_t wait = 0;
    for (;;) {
        while (!net_url()[0]) vTaskDelay(pdMS_TO_TICKS(1000));   // Wi-Fi につながるまで
        s_w->state = {};
        const Try r = attempt();
        if (r == GIVE_UP) break;
        if (s_w->state.up_at && now_ms() - s_w->state.up_at >= 30 * 1000) wait = 0;   // しばらく続いたら、待ち時間を初めに戻す
        wait = r == REFUSED ? 60 * 1000 : wait < 1000 ? 1000 : wait * 2 > 15 * 1000 ? 15 * 1000 : wait * 2;
        vTaskDelay(pdMS_TO_TICKS(wait));
    }
    ESP_LOGW(TAG, "ペアリングが解かれている。コンソールの muse pair でつなぎ直す");
    mbedtls_platform_zeroize(&s_w->pair, sizeof s_w->pair);
    vTaskSuspend(nullptr);   // 次の起動まで何もしない（スタックが PSRAM なので、自分では消えられない）
}

void muse_vm_start(void (*state)(char *json, size_t n)) {
    s_w = (Work *)heap_caps_calloc(1, sizeof *s_w, MALLOC_CAP_SPIRAM);
    if (!s_w) return;
    Work &w = *s_w;
    if (!muse_set_load(w.part) || strlen(w.part[MUSE_SET_ACCESS]) > MUSE_ACCESS_MAX || strlen(w.part[MUSE_SET_REFRESH]) > MUSE_REFRESH_MAX) {   // まだペアリングしていない
        heap_caps_free(s_w);
        s_w = nullptr;
        return;
    }
    strcpy(w.pair.access, w.part[MUSE_SET_ACCESS]);
    strcpy(w.pair.refresh, w.part[MUSE_SET_REFRESH]);
    w.part[MUSE_SET_ACCESS] = w.pair.access, w.part[MUSE_SET_REFRESH] = w.pair.refresh;
    nvs_handle_t h;
    size_t n = sizeof w.sdk;
    if (nvs_open("sc", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_str(h, "muse_sdk", w.sdk, &n) != ESP_OK) w.sdk[0] = '\0';
        nvs_close(h);
    }
    s_state = state;
    s_id.node_id = w.part[MUSE_SET_NODE];
    mglc_init(&w.carrier, nullptr, w.out, sizeof w.out, w.in, sizeof w.in);
    muse_control_init(&w.control, &w.carrier, &s_id, [](const char *line) { ESP_LOGI(TAG, "%s", line); });
    if (xTaskCreateWithCaps(task, "muse_vm", 16 * 1024, nullptr, 4, nullptr, MALLOC_CAP_SPIRAM) != pdPASS) ESP_LOGE(TAG, "Muse のタスクを作れない");
}
