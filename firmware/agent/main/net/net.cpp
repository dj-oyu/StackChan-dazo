// 設定の読み出しと Wi-Fi・時刻合わせ。つながった・切れたを仕様のイベントにして渡す
#include "net/net.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_idf_version.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "mbedtls/ssl.h"
#include "nvs.h"
#include "nvs_flash.h"

// ---------- TLS でつなぐたびにメモリが漏れるのを止める ----------
// CERTIFICATE_BUNDLE_CROSS_SIGNED_VERIFY のとき、ESP-IDF 6.0.1 は認証局の名前を写して渡すが、mbedTLS は写しの中身を消さない。
// 写しは child の issuer と同じで、child は確認が終わるまで残るので、写しを消して child の中を指す。
// どの通信にも効くように、登録する関数を差し替える（CMakeLists.txt の --wrap）。確認のしかたは変えない。
// ESP-IDF 6.2（ESP-Mosaico）は写さずに束や child の中を指すようになったので、そのまま渡す（消すとヒープの外を free して落ちる）
static int ca_without_leak(void *find, const mbedtls_x509_crt *child, mbedtls_x509_crt **ca) {
    int err = ((mbedtls_x509_crt_ca_cb_t)find)(nullptr, child, ca);   // ESP-IDF は ctx を使わない
    if (err || !*ca) return err;
    free((*ca)->subject_raw.p);
    (*ca)->subject_raw = child->issuer_raw;
    const mbedtls_x509_name *from = &child->issuer;
    for (mbedtls_x509_name *n = &(*ca)->subject; n && from; n = n->next, from = from->next) {
        free(n->oid.p);
        free(n->val.p);
        n->oid = from->oid;
        n->val = from->val;
    }
    return 0;
}
extern "C" void __real_mbedtls_ssl_conf_ca_cb(mbedtls_ssl_config *conf, mbedtls_x509_crt_ca_cb_t find, void *ctx);
extern "C" void __wrap_mbedtls_ssl_conf_ca_cb(mbedtls_ssl_config *conf, mbedtls_x509_crt_ca_cb_t find, void *) {
    if (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 2, 0)) __real_mbedtls_ssl_conf_ca_cb(conf, find, nullptr);
    else __real_mbedtls_ssl_conf_ca_cb(conf, ca_without_leak, (void *)find);
}

// よそのコード（microlink・zclaw・ESP-Mosaico のモジュールの管理）が立てるタスクのスタックを PSRAM に置く。内蔵 RAM は読み上げの合成の作業領域に回す。
// flash に書かないタスクだけ（書いている間はキャッシュが止まり、PSRAM のスタックを読めない）。
// どれも 1 回だけ立て、作り直さない（vTaskDelete で終わるので、作り直すとスタックが漏れる）
extern "C" BaseType_t __real_xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack, void *arg,
                                                     UBaseType_t prio, TaskHandle_t *h, BaseType_t core);
extern "C" BaseType_t __wrap_xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack, void *arg,
                                                     UBaseType_t prio, TaskHandle_t *h, BaseType_t core) {
    static const char *const ext[] = {"ml_derp_tx", "ml_coord", "ml_net_io", "tg_send", "module_event", "module_scan"};   // ml_wg_mgr は相手を NVS に書くので内蔵のまま
    for (const char *e : ext)
        if (name && strcmp(name, e) == 0) return xTaskCreatePinnedToCoreWithCaps(fn, name, stack, arg, prio, h, core, MALLOC_CAP_SPIRAM);
    return __real_xTaskCreatePinnedToCore(fn, name, stack, arg, prio, h, core);
}

static const char *TAG = "net";
static net_post_fn s_post;
static bool s_up;
static char s_url[40];

static void post(sc_event_kind_t k) {
    sc_event_t e = {};
    e.kind = k;
    s_post(&e);
}

static void read_str(nvs_handle_t h, const char *key, char *out, size_t n) {
    out[0] = '\0';
    nvs_get_str(h, key, out, &n);
}

bool net_load_config(NetConfig *c) {
    memset(c, 0, sizeof *c);
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    nvs_handle_t h;
    if (nvs_open("sc", NVS_READONLY, &h) == ESP_OK) {
        read_str(h, "wifi_ssid", c->wifi_ssid, sizeof c->wifi_ssid);
        read_str(h, "wifi_pass", c->wifi_pass, sizeof c->wifi_pass);
        read_str(h, "tg_token", c->tg_token, sizeof c->tg_token);
        read_str(h, "tg_chat", c->tg_chat, sizeof c->tg_chat);
        read_str(h, "ts_key", c->ts_key, sizeof c->ts_key);
        nvs_close(h);
    }
    // Wi-Fi がまだなら、元のファーム（esp-wifi-connect）が保存した "wifi" の ssid / password を使う
    if (!c->wifi_ssid[0] && nvs_open("wifi", NVS_READONLY, &h) == ESP_OK) {
        read_str(h, "ssid", c->wifi_ssid, sizeof c->wifi_ssid);
        if (!c->wifi_pass[0]) read_str(h, "password", c->wifi_pass, sizeof c->wifi_pass);   // パスワードだけを入れ直したとき
        nvs_close(h);
    }
    ESP_LOGI(TAG, "config: wifi=%s telegram=%s tailscale=%s", c->wifi_ssid[0] ? c->wifi_ssid : "(none)",
             c->tg_token[0] ? "yes" : "no", c->ts_key[0] ? "yes" : "no");
    return c->wifi_ssid[0] != '\0';
}

const char *const kConfigKeys[SC_SETTING_ITEMS] = {"wifi_ssid", "wifi_pass", "tg_token", "tg_chat", "ts_key", "llm_key"};

bool net_has_config(const NetConfig *c, int item) {
    const char *v[] = {c->wifi_ssid, c->wifi_pass, c->tg_token, c->tg_chat, c->ts_key};
    if (item < 5) return v[item][0] != '\0';
    size_t n = 0;   // Claude の鍵は zclaw が読むので、ここでは長さだけを見る
    nvs_handle_t h;
    if (nvs_open("sc", NVS_READONLY, &h) != ESP_OK) return false;
    bool has = nvs_get_str(h, kConfigKeys[item], nullptr, &n) == ESP_OK && n > 1;
    nvs_close(h);
    return has;
}

bool net_save_config(const char *key, const char *value) {
    static const size_t MAX[] = {sizeof(NetConfig::wifi_ssid), sizeof(NetConfig::wifi_pass), sizeof(NetConfig::tg_token),
                                 sizeof(NetConfig::tg_chat), sizeof(NetConfig::ts_key), 512};   // 読む側の大きさ（Claude の鍵は zclaw の LLM_API_KEY_BUF_SIZE）
    bool known = false;
    for (int i = 0; i < SC_SETTING_ITEMS; i++) known = known || (strcmp(kConfigKeys[i], key) == 0 && strlen(value) < MAX[i]);
    known = known || (strcmp(key, "oai_key") == 0 && strlen(value) < 256);   // OpenAI の鍵（Realtime。voice/realtime.cpp が読む）。本体では打たない
    known = known || (strcmp(key, "stt_key") == 0 && strlen(value) < 128) || (strcmp(key, "stt_url") == 0 && strlen(value) < 160);   // クラウドの文字起こし（voice/cloud_stt.cpp）
    known = known || (strcmp(key, "music_key") == 0 && strlen(value) < 128) || (strcmp(key, "music_url") == 0 && strlen(value) < 160);   // 曲を作る Space（net/music.cpp）
    known = known || (strcmp(key, "muse_sdk") == 0 && strlen(value) < 97);   // Muse の SDK トークン（muse_pair.cpp）
    for (const char *p = value; *p; p++) known = known && (unsigned char)*p >= ' ' && *p != 0x7f;   // 見えない字（貼り付けの失敗など）は書かない
    nvs_handle_t h;
    if (!known || nvs_open("sc", NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_str(h, key, value) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    ESP_LOGI("sc", "設定 %s を%s", key, ok ? "保存した" : "保存できない");   // ログ画面の要点に出る（apps/log.h）
    return ok;
}

bool net_load_choice(const char *key) {
    uint8_t v = 0;
    nvs_handle_t h;
    if (nvs_open("sc", NVS_READONLY, &h) != ESP_OK) return false;
    nvs_get_u8(h, key, &v);
    nvs_close(h);
    return v == 1;
}

void net_save_choice(const char *key, bool second) {
    nvs_handle_t h;
    bool ok = nvs_open("sc", NVS_READWRITE, &h) == ESP_OK;
    if (ok) {
        ok = nvs_set_u8(h, key, second) == ESP_OK && nvs_commit(h) == ESP_OK;
        nvs_close(h);
    }
    if (ok) ESP_LOGI("sc", "%s を保存した", key);
    else ESP_LOGW("sc", "%s を保存できない（再起動すると前の選択に戻る）", key);
}

static NetConfig s_cfg;

static void on_event(void *, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        static uint8_t s_reason;   // 理由が変わったときだけ出す（つなぎ直しはすぐくり返すので）
        uint8_t r = ((wifi_event_sta_disconnected_t *)data)->reason;
        if (r != s_reason) ESP_LOGW(TAG, "Wi-Fi につながらない（reason=%u）", (unsigned)(s_reason = r));
        if (s_up) post(SC_EV_WIFI_DOWN);   // 下の層から順に落ちる（tailnet・遠隔操作も消える）
        s_up = false;
        static bool s_scanned;   // SSID が見つからないときは 1 回だけ、見えている電波を出す（5 GHz の SSID は見えない）
        if (r == WIFI_REASON_NO_AP_FOUND && !s_scanned && esp_wifi_scan_start(nullptr, false) == ESP_OK) s_scanned = true;
        else esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        wifi_ap_record_t ap[12];
        uint16_t n = sizeof ap / sizeof *ap;
        if (esp_wifi_scan_get_ap_records(&n, ap) != ESP_OK) n = 0;
        ESP_LOGW(TAG, "%s が見えない。見えている Wi-Fi（2.4 GHz）は %u 個:", s_cfg.wifi_ssid, (unsigned)n);
        for (int i = 0; i < n; i++) ESP_LOGW(TAG, "  %s（ch %u、%d dBm）", (const char *)ap[i].ssid, ap[i].primary, ap[i].rssi);
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        auto *ip = (ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "ip=" IPSTR " （ブラウザで http://" IPSTR "/ を開く）", IP2STR(&ip->ip_info.ip), IP2STR(&ip->ip_info.ip));
        snprintf(s_url, sizeof s_url, "http://" IPSTR "/", IP2STR(&ip->ip_info.ip));   // WIFI_UP より先に書く
        s_up = true;
        post(SC_EV_WIFI_UP);
        post(SC_EV_INTERNET_UP);   // IP が取れたらインターネットにも出られるとみなす（つながらなければ各処理が失敗を返す）
        esp_netif_sntp_start();
    }
}

static void on_time(struct timeval *) { post(SC_EV_NTP_SYNC); }

const NetConfig *net_config() { return &s_cfg; }
const char *net_url() { return s_url; }

void net_start(const NetConfig *c, net_post_fn post_fn) {
    s_cfg = *c;
    s_post = post_fn;
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, nullptr);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, nullptr);
    wifi_config_t w = {};
    strncpy((char *)w.sta.ssid, c->wifi_ssid, sizeof w.sta.ssid);
    strncpy((char *)w.sta.password, c->wifi_pass, sizeof w.sta.password);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &w);
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    sntp.start = false;
    sntp.sync_cb = on_time;
    esp_netif_sntp_init(&sntp);
    ESP_ERROR_CHECK(esp_wifi_start());
}
