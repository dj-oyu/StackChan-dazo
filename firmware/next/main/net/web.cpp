// セントリーモードのブラウザのページ（LAN と tailnet の両方で待ち受け）。
//   80 番: ページ / 首（/head?d=u|d|l|r）/ 見張り（/sentry?on=1|0）/ 様子（/state）
//   81 番: 映像（/stream、MJPEG）。1 人まで。見ている間を「スマホがつないでいる」（remoteConnect）とする
// 映像は長くつなぎっぱなしになるので、ほかの要求を止めないように別のサーバーにしている
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "devices/devices.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "net/net.h"

static const char *TAG = "web";
static net_post_fn s_post;
static net_state_fn s_state;
static volatile bool s_viewing;

static const char PAGE[] = R"HTML(<!doctype html><html lang="ja"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>StackChan 見張り</title>
<style>body{margin:0;font-family:sans-serif;background:#111;color:#eee;text-align:center}
img{width:100%;max-width:640px;background:#000;aspect-ratio:4/3}
.pad{display:grid;grid-template-columns:repeat(3,64px);gap:8px;justify-content:center;margin:12px}
button{font-size:20px;padding:12px;border-radius:10px;border:0;background:#333;color:#eee}
.wide{width:200px;margin:6px}#st{color:#aaa;margin:8px}</style></head><body>
<img id="v" alt="映像">
<div id="st">…</div>
<button class="wide" onclick="cmd('/sentry?on=1')">見張りを始める</button>
<button class="wide" onclick="cmd('/sentry?on=0')">終える</button>
<div class="pad"><span></span><button onclick="cmd('/head?d=u')">▲</button><span></span>
<button onclick="cmd('/head?d=l')">◀</button><span></span><button onclick="cmd('/head?d=r')">▶</button>
<span></span><button onclick="cmd('/head?d=d')">▼</button><span></span></div>
<script>
document.getElementById('v').src = 'http://' + location.hostname + ':81/stream';
function cmd(p){ fetch(p).then(state); }
function state(){ fetch('/state').then(r => r.json()).then(s => {
  document.getElementById('st').textContent = (s.mode == 'Sentry' ? '見張り中' : '見張っていない') +
    '　止まったお知らせ ' + s.alerts + ' 回' + (s.mode == 'Sentry' ? '（変わらない回数 ' + s.still + '）' : '');
}).catch(() => {}); }
state(); setInterval(state, 5000);
</script></body></html>)HTML";

static void post(sc_event_kind_t k, int32_t arg) {
    sc_event_t e = {};
    e.kind = k;
    e.arg = arg;
    s_post(&e);
}

static esp_err_t page(httpd_req_t *r) {
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    return httpd_resp_send(r, PAGE, sizeof PAGE - 1);
}

static char query(httpd_req_t *r, const char *key) {
    char q[32], v[4] = "";
    if (httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK) httpd_query_key_value(q, key, v, sizeof v);
    return v[0];
}

static esp_err_t head(httpd_req_t *r) {
    const char *dirs = "udlr";
    const char *p = strchr(dirs, query(r, "d"));
    if (p && *p) post(SC_EV_REMOTE_CMD, (int32_t)(p - dirs) + 1);   // 1 上 2 下 3 左 4 右
    return httpd_resp_sendstr(r, "ok");
}

static esp_err_t sentry(httpd_req_t *r) {
    post(query(r, "on") == '1' ? SC_EV_SENTRY_START : SC_EV_SENTRY_STOP, 0);
    return httpd_resp_sendstr(r, "ok");
}

static esp_err_t state(httpd_req_t *r) {
    char buf[160];
    s_state(buf, sizeof buf);
    httpd_resp_set_type(r, "application/json");
    return httpd_resp_sendstr(r, buf);
}

static constexpr int kFrameMs = 100;   // 映像は 10 fps まで（CPU・Wi-Fi・PSRAM を使いきらない）
static esp_err_t stream(httpd_req_t *r) {
    if (s_viewing) {
        httpd_resp_set_status(r, "503 Busy");
        return httpd_resp_sendstr(r, "ほかの人が見ています");
    }
    static uint8_t *jpg;   // 見るのは 1 人ずつなので、1 つを使い回す
    if (!jpg) jpg = (uint8_t *)heap_caps_malloc(kJpegMax, MALLOC_CAP_SPIRAM);
    if (!jpg) return ESP_FAIL;
    s_viewing = true;
    post(SC_EV_REMOTE_CONNECT, 0);
    httpd_resp_set_type(r, "multipart/x-mixed-replace;boundary=frame");
    esp_err_t err = ESP_OK;
    while (err == ESP_OK) {
        int64_t start = esp_timer_get_time();
        size_t len = devices_camera_jpeg(jpg);
        if (!len) {   // 見張っていないとき（カメラが切れている）は待つ
            vTaskDelay(pdMS_TO_TICKS(500));
            err = httpd_resp_send_chunk(r, "\r\n", 2);   // 切れたことに気づくため
            continue;
        }
        char hdr[80];
        int n = snprintf(hdr, sizeof hdr, "\r\n--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n", (unsigned)len);
        err = httpd_resp_send_chunk(r, hdr, n);
        if (err == ESP_OK) err = httpd_resp_send_chunk(r, (const char *)jpg, len);
        int rest = kFrameMs - (int)((esp_timer_get_time() - start) / 1000);   // 間に合わなければ、待たずに次を撮る
        if (rest > 0) vTaskDelay(pdMS_TO_TICKS(rest));
    }
    s_viewing = false;
    post(SC_EV_REMOTE_DISCONNECT, 0);
    ESP_LOGI(TAG, "stream closed");
    return ESP_FAIL;
}

static httpd_handle_t start(uint16_t port, uint16_t ctrl, const httpd_uri_t *uris, int n) {
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = port;
    cfg.ctrl_port = ctrl;
    cfg.stack_size = 6144;
    cfg.task_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;   // 内蔵 RAM を空ける（ハンドラーは flash に書かないので PSRAM でよい）
    httpd_handle_t h = nullptr;
    if (httpd_start(&h, &cfg) != ESP_OK) return nullptr;
    for (int i = 0; i < n; i++) httpd_register_uri_handler(h, &uris[i]);
    return h;
}

void net_web_start(net_post_fn post_fn, net_state_fn state_fn) {
    s_post = post_fn;
    s_state = state_fn;
    static const httpd_uri_t main_uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = page, .user_ctx = nullptr},
        {.uri = "/head", .method = HTTP_GET, .handler = head, .user_ctx = nullptr},
        {.uri = "/sentry", .method = HTTP_GET, .handler = sentry, .user_ctx = nullptr},
        {.uri = "/state", .method = HTTP_GET, .handler = state, .user_ctx = nullptr},
    };
    static const httpd_uri_t stream_uris[] = {
        {.uri = "/stream", .method = HTTP_GET, .handler = stream, .user_ctx = nullptr},
    };
    start(80, 32768, main_uris, 4);
    start(81, 32769, stream_uris, 1);
}
