#include "muse_ble.h"
#include <string.h>
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/message_buffer.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "mg_link_setup.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static const char *TAG = "muse_ble";
static MessageBufferHandle_t s_events;   // 先頭の 1 バイトが種類。書くのは NimBLE のタスクだけ、読むのはペアリングのタスクだけ
static volatile uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static volatile bool s_subscribed;
static uint16_t s_tx;
static char s_name[30];
static bool s_set_up;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static char s_status[40];
static size_t s_status_n;

// provision_v2 は約 3.5 KB を分けて書いてくる。ペアリングのタスクが鍵の計算をしている間も、ここにためる
static EXT_RAM_BSS_ATTR uint8_t s_out[1 + MUSE_BLE_WRITE_MAX];   // NimBLE のタスクだけが使う。中身（s_out + 1 から n バイト）を入れてから post
static bool post(muse_ble_event_t ev, size_t n)
{
    s_out[0] = (uint8_t)ev;
    const bool ok = xMessageBufferSend(s_events, s_out, 1 + n, pdMS_TO_TICKS(2000)) == 1 + n;
    if (!ok) ESP_LOGE(TAG, "event %d lost", (int)ev);
    return ok;
}

static int access_cb(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *c, void *arg)
{
    (void)conn, (void)arg;
    if (c->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint16_t n = 0;
        if (ble_hs_mbuf_to_flat(c->om, s_out + 1, MUSE_BLE_WRITE_MAX, &n) != 0) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        return post(MUSE_BLE_WRITE, n) ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (c->op == BLE_GATT_ACCESS_OP_READ_CHR && attr == s_tx) {
        char st[sizeof s_status];
        portENTER_CRITICAL(&s_mux);
        const size_t n = s_status_n;
        memcpy(st, s_status, n);
        portEXIT_CRITICAL(&s_mux);
        return os_mbuf_append(c->om, st, n) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static const ble_uuid128_t k_svc = BLE_UUID128_INIT(MGLS_SERVICE_UUID_LE);
static const ble_uuid128_t k_rx = BLE_UUID128_INIT(MGLS_RX_UUID_LE);
static const ble_uuid128_t k_tx = BLE_UUID128_INIT(MGLS_TX_UUID_LE);
static const struct ble_gatt_svc_def k_svcs[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = &k_svc.u, .characteristics = (struct ble_gatt_chr_def[]){
        {.uuid = &k_rx.u, .access_cb = access_cb, .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP},
        {.uuid = &k_tx.u, .access_cb = access_cb, .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY, .val_handle = &s_tx},
        {0}}},
    {0}};

static int gap_cb(struct ble_gap_event *e, void *arg);

static void advertise(void)
{
    uint8_t ad[31], rsp[31];
    const size_t n = mgls_adv_build(ad, sizeof ad, s_set_up), len = strlen(s_name);
    ad[n - 1] &= (uint8_t)~MGLS_ADV_FLAG_GADGET;   // 命令は BLE（mgcommands）でなく Wi-Fi で受けるので、BLE の Gadget とは名乗らない
    rsp[0] = (uint8_t)(len + 1), rsp[1] = BLE_HS_ADV_TYPE_COMP_NAME;
    memcpy(rsp + 2, s_name, len);
    const struct ble_gap_adv_params p = {.conn_mode = BLE_GAP_CONN_MODE_UND, .disc_mode = BLE_GAP_DISC_MODE_GEN};
    int rc = ble_gap_adv_set_data(ad, (int)n);
    if (!rc) rc = ble_gap_adv_rsp_set_data(rsp, (int)len + 2);
    if (!rc) rc = ble_gap_adv_start(BLE_OWN_ADDR_PUBLIC, NULL, BLE_HS_FOREVER, &p, gap_cb, NULL);
    if (rc) ESP_LOGE(TAG, "advertise rc=%d", rc);
    else ESP_LOGI(TAG, "advertising as %s", s_name);
}

static int gap_cb(struct ble_gap_event *e, void *arg)
{
    (void)arg;
    switch (e->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (e->connect.status) {
            advertise();
            break;
        }
        s_subscribed = false;
        s_conn = e->connect.conn_handle;
        post(MUSE_BLE_UP, 0);
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        ESP_LOGI(TAG, "disconnected, reason %d", e->disconnect.reason);
        post(MUSE_BLE_DOWN, 0);
        advertise();
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (e->subscribe.attr_handle == s_tx) s_subscribed = e->subscribe.cur_notify;
        break;
    case BLE_GAP_EVENT_MTU:
        memcpy(s_out + 1, &e->mtu.value, sizeof e->mtu.value);
        post(MUSE_BLE_MTU, sizeof e->mtu.value);
        break;
    default: break;
    }
    return 0;
}

static void on_reset(int reason) { ESP_LOGE(TAG, "host reset %d", reason); }

static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

bool muse_ble_start(const char *name, bool set_up)
{
    if (strlen(name) >= sizeof s_name) return false;
    strcpy(s_name, name);
    s_set_up = set_up;
    s_events = xMessageBufferCreateWithCaps(8 * 1024, MALLOC_CAP_SPIRAM);
    if (!s_events || nimble_port_init() != ESP_OK) return false;
    ble_hs_cfg.sync_cb = advertise;
    ble_hs_cfg.reset_cb = on_reset;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (ble_gatts_count_cfg(k_svcs) || ble_gatts_add_svcs(k_svcs) || ble_svc_gap_device_name_set(s_name)) return false;
    nimble_port_freertos_init(host_task);
    return true;
}

int muse_ble_next(muse_ble_event_t *ev, uint8_t *data, int wait_ms)
{
    static EXT_RAM_BSS_ATTR uint8_t b[1 + MUSE_BLE_WRITE_MAX];
    const size_t n = xMessageBufferReceive(s_events, b, sizeof b, pdMS_TO_TICKS(wait_ms));
    if (!n) return -1;
    *ev = (muse_ble_event_t)b[0];
    memcpy(data, b + 1, n - 1);
    return (int)n - 1;
}

int muse_ble_notify(const uint8_t *data, size_t n)
{
    const uint16_t conn = s_conn;
    if (conn == BLE_HS_CONN_HANDLE_NONE || !s_subscribed) return -1;
    struct os_mbuf *om = ble_hs_mbuf_from_flat(data, (uint16_t)n);
    if (!om) return MGLS_AGAIN;
    const int rc = ble_gatts_notify_custom(conn, s_tx, om);   // om は失敗しても NimBLE が返す
    return rc == 0 ? MGLS_OK : rc == BLE_HS_ENOMEM ? MGLS_AGAIN : -1;
}

void muse_ble_disconnect(void)
{
    const uint16_t conn = s_conn;
    if (conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
}

void muse_ble_status(const char *s, size_t n)
{
    if (n > sizeof s_status) n = sizeof s_status;
    portENTER_CRITICAL(&s_mux);
    memcpy(s_status, s, n);
    s_status_n = n;
    portEXIT_CRITICAL(&s_mux);
}
