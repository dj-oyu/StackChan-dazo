// Telegram に写真つきで知らせる（sendPhoto、multipart/form-data）。主のタスクを止めないよう別タスクで送る。
// 断片化しないように、タスクも写真の置き場も初めに 1 回だけ作って使い回す（どちらも PSRAM。このタスクはフラッシュに書かない）
#include <stdio.h>
#include "devices/devices.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "net/net.h"

static const char *TAG = "tg";
static const char *BOUNDARY = "scstackchanboundary";

static QueueHandle_t s_jobs;   // 添える文（const char *）
static uint8_t *s_jpg;

static void send(const char *caption) {
    const NetConfig *c = net_config();
    if (!c->tg_token[0] || !c->tg_chat[0]) { ESP_LOGW(TAG, "Telegram の設定がない（agent/provision.ps1）"); return; }
    size_t len = devices_camera_jpeg(s_jpg);
    if (!len) { ESP_LOGW(TAG, "写真を撮れない"); return; }
    char head[512], url[128];
    int hn = snprintf(head, sizeof head,
                      "--%s\r\nContent-Disposition: form-data; name=\"chat_id\"\r\n\r\n%s\r\n"
                      "--%s\r\nContent-Disposition: form-data; name=\"caption\"\r\n\r\n%s\r\n"
                      "--%s\r\nContent-Disposition: form-data; name=\"photo\"; filename=\"sentry.jpg\"\r\n"
                      "Content-Type: image/jpeg\r\n\r\n",
                      BOUNDARY, c->tg_chat, BOUNDARY, caption, BOUNDARY);
    char tail[48];
    int tn = snprintf(tail, sizeof tail, "\r\n--%s--\r\n", BOUNDARY);
    snprintf(url, sizeof url, "https://api.telegram.org/bot%s/sendPhoto", c->tg_token);
    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.method = HTTP_METHOD_POST;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.timeout_ms = 20000;
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    char ctype[64];
    snprintf(ctype, sizeof ctype, "multipart/form-data; boundary=%s", BOUNDARY);
    esp_http_client_set_header(h, "Content-Type", ctype);
    esp_err_t err = esp_http_client_open(h, hn + (int)len + tn);
    if (err == ESP_OK) {
        esp_http_client_write(h, head, hn);
        esp_http_client_write(h, (const char *)s_jpg, (int)len);
        esp_http_client_write(h, tail, tn);
        esp_http_client_fetch_headers(h);
        int status = esp_http_client_get_status_code(h);
        ESP_LOG_LEVEL(status == 200 ? ESP_LOG_INFO : ESP_LOG_WARN, TAG, "sendPhoto status=%d", status);
    } else {
        ESP_LOGW(TAG, "sendPhoto に失敗: %s", esp_err_to_name(err));
    }
    esp_http_client_cleanup(h);
}

static void task(void *) {
    const char *caption;
    for (;;)
        if (xQueueReceive(s_jobs, &caption, portMAX_DELAY) == pdTRUE) send(caption);
}

void net_tg_start() {
    s_jpg = (uint8_t *)heap_caps_malloc(kJpegMax, MALLOC_CAP_SPIRAM);
    QueueHandle_t q = xQueueCreate(2, sizeof(const char *));
    if (!s_jpg || !q) return;
    s_jobs = q;
    if (xTaskCreateWithCaps(task, "tg_photo", 8192, nullptr, 4, nullptr, MALLOC_CAP_SPIRAM) != pdPASS) s_jobs = nullptr;
}

void net_tg_send_photo(const char *caption) {
    if (!s_jobs || xQueueSend(s_jobs, &caption, 0) != pdTRUE) ESP_LOGW(TAG, "写真を送る順番待ちに入れられない");
}
