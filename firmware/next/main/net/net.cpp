// 設定の読み出しと Wi-Fi・時刻合わせ。つながった・切れたを仕様のイベントにして渡す
#include "net/net.h"
#include <stdio.h>
#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "nvs_flash.h"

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
        read_str(h, "password", c->wifi_pass, sizeof c->wifi_pass);
        nvs_close(h);
    }
    ESP_LOGI(TAG, "config: wifi=%s telegram=%s tailscale=%s", c->wifi_ssid[0] ? c->wifi_ssid : "(none)",
             c->tg_token[0] ? "yes" : "no", c->ts_key[0] ? "yes" : "no");
    return c->wifi_ssid[0] != '\0';
}

bool net_save_config(const char *key, const char *value) {
    static const char *KEYS[] = {"wifi_ssid", "wifi_pass", "tg_token", "tg_chat", "ts_key"};
    bool known = false;
    for (const char *k : KEYS) known = known || strcmp(k, key) == 0;
    nvs_handle_t h;
    if (!known || nvs_open("sc", NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_str(h, key, value) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    ESP_LOGI(TAG, "config %s saved (%d chars)", key, (int)strlen(value));
    return ok;
}

static void on_event(void *, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_up) post(SC_EV_WIFI_DOWN);   // 下の層から順に落ちる（tailnet・遠隔操作も消える）
        s_up = false;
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

static NetConfig s_cfg;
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
