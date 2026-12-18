// Tailscale（microlink）。auth key が設定されているときだけ動かす。
// 参加すると tailnet の 100.x の口が lwIP に足され、ページ（web.cpp）はそのまま tailnet からも開ける。
// 受け入れる相手は tailnet の ACL に従う（CONFIG_ML_PACKET_FILTER_ENFORCE）。
#include "net/net.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "microlink.h"
#if CONFIG_SC_BOARD_MOSAICO
#include <atomic>
#include "esp_freertos_hooks.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif

static const char *TAG = "tailnet";
static microlink_t *s_ml;

// microlink のタスクから呼ばれる。ログに出すだけ（状態は主のタスクが net_tailnet_tick で見る）
static void on_state(microlink_t *ml, microlink_state_t st, void *) {
    char ip[16] = "-";
    if (st == ML_STATE_CONNECTED) microlink_ip_to_str(microlink_get_vpn_ip(ml), ip);
    if (st == ML_STATE_AUTH_FAILED) ESP_LOGE(TAG, "auth key が使えない（期限切れ・取り消し・承認待ち）");
    ESP_LOGI(TAG, "state=%d ip=%s internal=%u", (int)st, ip, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

#if CONFIG_SC_BOARD_MOSAICO
// CPU1 で合成が休むたびに通信が走ると、5 秒後に CPU0 で TWDT が鳴り、I2S が遅れる。
// アイドルが一度でも動いたら次の主ループで元の優先度に戻す。
static std::atomic<bool> idle_seen;
static bool IRAM_ATTR note_idle() {
    idle_seen.store(true, std::memory_order_relaxed);
    return true;
}
static TaskHandle_t wg, coord;
static UBaseType_t wg_prio, coord_prio;
static TickType_t last_idle;
static bool yielding;
static void share_cpu() {
    if (!wg || !coord) return;
    TickType_t now = xTaskGetTickCount();
    if (idle_seen.exchange(false, std::memory_order_relaxed)) last_idle = now;
    bool pause = now - last_idle >= pdMS_TO_TICKS(1500);
    if (pause == yielding) return;
    yielding = pause;
    vTaskPrioritySet(wg, pause ? tskIDLE_PRIORITY : wg_prio);
    vTaskPrioritySet(coord, pause ? tskIDLE_PRIORITY : coord_prio);
}
#endif

void net_tailnet_start() {
    if (s_ml) {   // Wi-Fi がつなぎ直った: 鍵と相手の一覧はそのままで、口だけ開き直す
        microlink_rebind(s_ml);
        return;
    }
    if (!net_config()->ts_key[0]) return;
    microlink_config_t c = {};
    c.auth_key = net_config()->ts_key;
    c.device_name = "stackchan";
    c.enable_derp = c.enable_stun = c.enable_disco = true;
    microlink_t *ml = microlink_init(&c);
    if (!ml) { ESP_LOGE(TAG, "microlink_init failed"); return; }
    microlink_set_state_callback(ml, on_state, nullptr);
    if (microlink_start(ml) != ESP_OK) {
        ESP_LOGE(TAG, "microlink_start failed");
        microlink_destroy(ml);
        return;
    }
    s_ml = ml;
#if CONFIG_SC_BOARD_MOSAICO
    // start 成功後は停止せず、再接続も同じタスクを使う。
    wg = xTaskGetHandle("ml_wg_mgr");
    coord = xTaskGetHandle("ml_coord");
    if (wg && coord && esp_register_freertos_idle_hook_for_cpu(note_idle, 1) == ESP_OK) {
        wg_prio = uxTaskPriorityGet(wg);
        coord_prio = uxTaskPriorityGet(coord);
        last_idle = xTaskGetTickCount();
    } else {
        wg = nullptr;
        ESP_LOGW(TAG, "CPU1 のアイドルを監視できない");
    }
#endif
}

bool net_tailnet_tick() {
#if CONFIG_SC_BOARD_MOSAICO
    share_cpu();
#endif
    return s_ml && microlink_is_connected(s_ml) && microlink_get_vpn_ip(s_ml) != 0;
}
