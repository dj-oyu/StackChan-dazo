#include "muse_pair.h"
#include <atomic>
#include <stdio.h>
#include <string.h>
#include "apps/text.h"
#include "devices/devices.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_phy_init.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/platform_util.h"
#include "mg_link_setup.h"
#include "mu.h"
#include "muse_ble.h"
#include "net/net.h"
#include "nvs.h"

static const char *TAG = "muse";
static __NOINIT_ATTR uint32_t s_want;   // 再起動では消えない
static constexpr uint32_t kWant = 0x4d757365;

void muse_pair_request() {
    s_want = kWant;
    esp_restart();
}

bool muse_pair_wanted() {
    const bool want = s_want == kWant;
    s_want = 0;
    return want;
}

// ---------- NVS の "muse" / "set" ----------
// 1 つの blob に、0 で終わる文字列を順に入れる: node_id、アクセストークン、リフレッシュトークン、ユーザー名、API の URL、Noise のホスト、VM。
// NVS は新しい blob を書き終えてから前のものを消すので、途中で電源が切れても、組が半分だけ新しくなることはない。
// BLE の gadget が使う鍵 K は入れない（アクセストークンと node_id からいつでも作れる。mgtp_derive_key）
static bool has_set(void *) {
    nvs_handle_t h;
    size_t n = 0;
    if (nvs_open("muse", NVS_READONLY, &h) != ESP_OK) return false;
    const bool has = nvs_get_blob(h, "set", nullptr, &n) == ESP_OK && n > 0;
    nvs_close(h);
    return has;
}

static EXT_RAM_BSS_ATTR mgls_config_t s_cfg;

bool muse_set_save(const char *const part[MUSE_SET_PARTS]) {
    size_t n = 0;
    for (int i = 0; i < MUSE_SET_PARTS; i++) n += strlen(part[i]) + 1;
    char *b = (char *)heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM), *w = b;
    if (!b) return false;
    for (int i = 0; i < MUSE_SET_PARTS; i++) w = stpcpy(w, part[i]) + 1;
    nvs_handle_t h;
    esp_err_t err = nvs_open("muse", NVS_READWRITE, &h);
    if (!err) {
        err = nvs_set_blob(h, "set", b, n);
        // 空きが足りなければ、電波の校正の控え（約 2 KB。次に電波を使うときに作り直される）を消して、もう一度だけ書く
        if (err == ESP_ERR_NVS_NOT_ENOUGH_SPACE && !esp_phy_erase_cal_data_in_nvs()) err = nvs_set_blob(h, "set", b, n);
        if (err == ESP_ERR_NVS_REMOVE_FAILED) err = ESP_OK;   // 新しい組は書けている。前のものは、次に NVS を開くときに消える
        if (!err) err = nvs_commit(h);
        nvs_close(h);
    }
    mbedtls_platform_zeroize(b, n);
    heap_caps_free(b);
    ESP_LOGI(TAG, "デバイストークンを%s（アクセス %u 字、リフレッシュ %u 字）%s", err ? "保存できない: " : "保存した", (unsigned)strlen(part[MUSE_SET_ACCESS]),
             (unsigned)strlen(part[MUSE_SET_REFRESH]), err ? esp_err_to_name(err) : "");
    return !err;
}

bool muse_set_load(const char *part[MUSE_SET_PARTS]) {
    nvs_handle_t h;
    size_t n = 0;
    if (nvs_open("muse", NVS_READONLY, &h) != ESP_OK) return false;
    char *b = nvs_get_blob(h, "set", nullptr, &n) == ESP_OK && n ? (char *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM) : nullptr;
    bool ok = b && nvs_get_blob(h, "set", b, &n) == ESP_OK && b[n - 1] == '\0';
    nvs_close(h);
    size_t at = 0;
    for (int i = 0; ok && i < MUSE_SET_PARTS; i++) {
        ok = at < n;
        if (ok) part[i] = b + at, at += strlen(b + at) + 1;
    }
    if (!ok) heap_caps_free(b);
    return ok;
}

static int commit(void *, const mgls_credentials_t *c) {
    char node[MGLS_ID_MAX + 1];
    if (mgls_stored_node_id(&s_cfg, c->flags, node) < 0) return -1;
    char *tok = (char *)heap_caps_calloc(1, c->access_len + c->refresh_len + 2, MALLOC_CAP_SPIRAM);   // 受け取った 2 つは 0 で終わっていない
    if (!tok) return -1;
    char *refresh = tok + c->access_len + 1;
    memcpy(tok, c->access_token, c->access_len);
    memcpy(refresh, c->refresh_token, c->refresh_len);
    auto or_empty = [](const char *s) { return s ? s : ""; };
    const char *part[MUSE_SET_PARTS] = {node, tok, refresh, or_empty(c->username), or_empty(c->api_url_v2), or_empty(c->noise_host), or_empty(c->preferred_vm_id)};
    const bool ok = muse_set_save(part);
    mbedtls_platform_zeroize(tok, c->access_len + c->refresh_len + 2);
    heap_caps_free(tok);
    return ok ? 0 : -1;
}

static int forget(void *) {
    nvs_handle_t h;
    if (nvs_open("muse", NVS_READWRITE, &h) != ESP_OK) return -1;
    esp_err_t err = nvs_erase_key(h, "set");
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (!err) err = nvs_commit(h);
    nvs_close(h);
    return err ? -1 : 0;
}

// ---------- 画面 ----------
enum Page { WAIT, TALK, CONFIRM, RECEIVE, DONE, STORAGE, NO_TOKEN, NO_BLE };
static Page s_page;
static char s_name[30];
static uint32_t s_gen;                  // 描き直すたびに増やす（mu の鍵を持って）
static std::atomic<uint32_t> s_landed;  // 液晶に出し終えた s_gen
static std::atomic<int64_t> s_landed_us;   // その時刻
static constexpr int64_t kTouchUs = 20 * 1000;
static mu_obj_t *s_screen;
static constexpr int kBtnX = 60, kBtnY = 160, kBtnW = 200, kBtnH = 56;

static const char *button() {
    return s_page == CONFIRM ? "つなぐ" : s_page == WAIT || s_page == TALK ? "やめる" : s_page >= STORAGE ? "もどる" : nullptr;
}

static void draw(mu_obj_t *, const mu_dc_t *dc, const mu_area_t *) {
    const int rows = mu_h(&dc->buf_area);
    const Band b = band_at(dc->buf, dc->buf_area.y1, rows);
    memset(dc->buf, 0, kPanelW * rows * sizeof *dc->buf);
    static const char *const kText[] = {
        "Muse アプリの Settings → Devices で、次の名前を選んでください。",
        "Muse アプリと話しています。",
        "Muse アプリとつなぎますか？",
        "Muse アプリで Wi-Fi を選ぶ画面が出たら、出てきた名前をそのまま選んでください。",
        "つながりました。普段の画面に戻ります。",
        "受け取った鍵を保存できませんでした。",
        "SDK トークンがまだありません。PC で provision.ps1 を実行して入れてください。",
        "Bluetooth を始められませんでした。"};
    draw_text(b, 12, 16, kScreenW - 24, rgb565(0xFFFFFF), kText[s_page]);
    if (s_page == WAIT) draw_text(b, (kScreenW - text_width(s_name)) / 2, 108, kScreenW, rgb565(0x7FD4FF), s_name);
    if (const char *t = button()) {
        fill_rect(b, kBtnX, kBtnY, kBtnW, kBtnH, rgb565(s_page == CONFIRM ? 0x1F6FEB : 0x333A44));
        draw_text(b, kBtnX + (kBtnW - text_width(t)) / 2, kBtnY + (kBtnH - kLineH) / 2, kBtnW, rgb565(0xFFFFFF), t);
    }
}

static void show(Page p) {
    mu_lock(-1);
    s_page = p;
    s_gen++;
    mu_obj_invalidate(s_screen);
    mu_unlock();
}

// 内蔵 RAM・このタスクのスタックの最小の空き（バイト）と、NVS の空き（1 つ 32 バイト。トークンの組は約 70 個。入れ替えの間は 2 組分が要る）
static void memory(const char *at) {
    nvs_stats_t nvs = {};
    nvs_get_stats(nullptr, &nvs);
    printf("{\"muse\":\"%s\",\"internal\":%u,\"largest\":%u,\"min\":%u,\"stack\":%u,\"nvs\":%u}\n", at, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)uxTaskGetStackHighWaterMark(nullptr), (unsigned)nvs.available_entries);
    fflush(stdout);
}

// ---------- ペアリング（mg_link_setup。どれも muse_pair_run のタスクで動く） ----------
static mgls_t s_setup;
static char s_ssid[sizeof(NetConfig::wifi_ssid)];
static EXT_RAM_BSS_ATTR char s_sdk[MGLS_SDK_TOKEN_MAX + 1];
static uint32_t s_scan;        // 答えていない wifi_scan
static bool s_scanning;

static void event(void *, enum mgls_event ev) {
    switch (ev) {
    case MGLS_EV_SESSION_STARTED: show(TALK); break;
    case MGLS_EV_CONFIRMED: show(RECEIVE); break;
    case MGLS_EV_PROVISIONED: show(DONE); break;
    case MGLS_EV_STORAGE_FAILED: show(STORAGE); break;
    case MGLS_EV_CONFIRM_TIMEOUT:
    case MGLS_EV_SESSION_ENDED: if (s_page < DONE) show(WAIT); break;
    default: break;   // 確認の画面は、mgls_prompt_seq が変わったら出す（muse_pair_run）
    }
}

// Wi-Fi は StackChan の設定をそのまま使う。アプリにはその 1 つだけを、パスワードの要らない形で見せ、選ばれたら受け取りに進む
// （SDK の Linux 版も、つながっている 1 つだけを見せて同じようにする）。ここではつながないので、トークンが使えるかは普段の起動で分かる
static void scan_answer() {
    const mgls_wifi_ap_t ap = {s_ssid, (uint8_t)strlen(s_ssid), -50, false};
    s_scanning = mgls_wifi_scan_result(&s_setup, s_scan, &ap, ap.ssid_len ? 1 : 0) == MGLS_AGAIN;
}

static int wifi_join(void *, uint32_t token, const mgls_credentials_t *c) {
    if (s_ssid[0] && strcmp(c->ssid, s_ssid) == 0) mgls_wifi_progress(&s_setup, token, MGLS_WIFI_READY);
    else mgls_wifi_failed(&s_setup, token, MGLS_WIFI_NOT_FOUND);
    return 0;
}

static void *borrow(void *, size_t need) {
    static EXT_RAM_BSS_ATTR mgls_workspace_t ws;   // 使うのは 1 つのタスクだけ
    return need <= sizeof ws ? &ws : nullptr;
}

static bool setup_init() {
    static uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_BT);
    s_cfg.bd_addr = mac;
    s_cfg.firmware_version = "stackchan";
    s_cfg.borrow = borrow;
    s_cfg.release = [](void *, void *) {};
    s_cfg.notify = [](void *, const uint8_t *d, size_t n) { return muse_ble_notify(d, n); };
    s_cfg.disconnect = [](void *) { muse_ble_disconnect(); };
    s_cfg.random = [](void *, uint8_t *o, size_t n) { esp_fill_random(o, n); return 0; };   // BLE が動いている間は本物の乱数
    s_cfg.commit = commit;
    s_cfg.erase = forget;
    s_cfg.sdk_token = [](void *, size_t *n) -> const char * { *n = strlen(s_sdk); return s_sdk; };
    s_cfg.event = event;
    s_cfg.log = [](void *, const char *f, long a, long b) {   // 長さと番号だけで、鍵は来ない
        char line[128];
        snprintf(line, sizeof line, f, a, b);
        ESP_LOGI(TAG, "%s", line);
    };
    s_cfg.set_up = has_set;
    s_cfg.may_prompt = [](void *, uint32_t since) { return since >= MGLS_RESETUP_PROMPT_MS; };
    s_cfg.wifi = MGLS_WIFI_OPTIONAL;
    s_cfg.wifi_join = wifi_join;
    s_cfg.wifi_scan = [](void *, uint32_t token) { s_scan = token; scan_answer(); return 0; };
    return mgls_format_name(s_name, sizeof s_name, "StackChan", mac) && mgls_init(&s_setup, &s_cfg) == MGLS_OK;
}

// コンソールは、設定（cfg）・書き込み（flash・crc）・再起動だけを受ける
static void console() {
    static EXT_RAM_BSS_ATTR char line[640];
    static size_t n;
    for (uint8_t c; devices_console_read(&c) == 1;) {
        if (c != '\n' && c != '\r') {
            if (n + 1 < sizeof line) line[n++] = (char)c;
            continue;
        }
        line[n] = '\0', n = 0;
        if (mosaico_usb_command(line)) return;
        if (strcmp(line, "reboot") == 0) esp_restart();
        if (strncmp(line, "cfg ", 4) == 0) {
            char *value = strchr(line + 4, ' ');
            if (value) *value++ = '\0';
            printf("{\"cfg\":\"%s\"}\n", value && net_save_config(line + 4, value) ? "ok" : "bad"), fflush(stdout);
            mbedtls_platform_zeroize(line, sizeof line);
        }
    }
}

void muse_pair_run() {
    devices_init();
    mu_lock(-1);
    text_init();
    s_screen = mu_obj_create(mu_screen_create(), 0, 0, kPanelW, kPanelH);   // 最初に作った画面が、そのまま出る
    s_screen->draw = draw;
    s_screen->flags |= MU_OPAQUE;
    mu_add_frame_hook([](const mu_frame_stats_t *, void *) {
        if (s_landed != s_gen) s_landed_us = esp_timer_get_time();
        s_landed = s_gen;
    }, nullptr);
    mu_unlock();
    static EXT_RAM_BSS_ATTR NetConfig net;   // 使うのは Wi-Fi の名前だけ
    net_load_config(&net);
    strcpy(s_ssid, net.wifi_ssid);
    mbedtls_platform_zeroize(&net, sizeof net);
    nvs_handle_t h;
    if (nvs_open("sc", NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof s_sdk;
        if (nvs_get_str(h, "muse_sdk", s_sdk, &n) != ESP_OK) s_sdk[0] = '\0';
        nvs_close(h);
    }
    memory("before");
    const bool ble = s_sdk[0] && setup_init() && muse_ble_start(s_name, has_set(nullptr));
    show(!s_sdk[0] ? NO_TOKEN : ble ? WAIT : NO_BLE);
    memory("ble");

    constexpr int64_t kGiveUp = 10 * 60 * 1000;   // だれもつながないまま放っておかれたら、普段の起動に戻る
    int64_t busy = 0, done = 0;
    bool down = false;
    int hit = -1;   // ボタンに触れ始めたときの画面。離すまでに画面が変わったら、何もしない
    uint32_t seq = 0, up = 0, at_down = 0;   // 出している確認の番号、指が離れていたときに出ていた番号（mg_link_setup の INTEGRATION.md 5 章）
    for (;;) {
        static EXT_RAM_BSS_ATTR uint8_t data[MUSE_BLE_WRITE_MAX];
        muse_ble_event_t ev;
        for (int n, wait = 10; ble && (n = muse_ble_next(&ev, data, wait)) >= 0; wait = 0) {
            const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
            if (ev == MUSE_BLE_UP) mgls_connected(&s_setup, now);
            else if (ev == MUSE_BLE_DOWN) mgls_disconnected(&s_setup);
            else if (ev == MUSE_BLE_MTU) mgls_mtu_changed(&s_setup, (uint16_t)(data[0] | data[1] << 8));
            else mgls_rx(&s_setup, data, (size_t)n), mgls_poll(&s_setup, now);
        }
        const int64_t now = esp_timer_get_time() / 1000;
        if (ble) {
            mgls_poll(&s_setup, (uint32_t)now);
            if (s_scanning) scan_answer();
            char st[40];
            muse_ble_status(st, mgls_read_status(&s_setup, st, sizeof st));
        }
        // 触れたことは、今の画面が出る前の番号で読む。そのあとで番号を新しくするので、画面が出る前から触れていた指では決まらない。
        // 読むのは 10 ms ごとなので、画面が出てすぐに見つかった指も、出る前から触れていたかもしれないものとして数えない
        TouchSample t;
        while (devices_touch(&t)) {
            const int x = screen_x(t.x), y = screen_y(t.y);
            const bool in = x >= kBtnX && x < kBtnX + kBtnW && y >= kBtnY && y < kBtnY + kBtnH;
            if (t.down && !down) hit = in && button() ? s_page : -1, at_down = t.t > s_landed_us + kTouchUs ? up : 0;
            if (!t.down && down && hit == s_page && in) {
                if (s_page == CONFIRM) mgls_confirm_gesture(&s_setup, at_down);
                else esp_restart();
            }
            down = t.down;
        }
        const uint32_t want = ble ? mgls_prompt_seq(&s_setup) : 0;
        if (want && want != seq) show(CONFIRM);   // 別の hello が確認を引き継いだ。出し直してから押せるようにする
        seq = want;
        if (!down) up = s_page == CONFIRM && s_landed == s_gen ? seq : 0;

        console();
        if (mgls_session_active(&s_setup)) busy = now;
        if (s_page != DONE) done = 0;
        if (s_page == DONE && mgls_idle(&s_setup)) {   // auth_ok を送り終えてから
            if (!done) done = now, memory("done");
            if (now - done > 4000) esp_restart();
        } else if (now - busy > kGiveUp) {
            ESP_LOGW(TAG, "だれもつながないので、普段の起動に戻る");
            esp_restart();
        }
    }
}
