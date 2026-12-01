// Telegram に写真つきで知らせる（sendPhoto、multipart/form-data）。主のタスクを止めないよう別タスクで送る
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "devices/devices.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "net/net.h"

static const char *TAG = "tg";
static const char *BOUNDARY = "scstackchanboundary";

struct Job { char caption[96]; };

static void send(const Job *job) {
    const NetConfig *c = net_config();
    if (!c->tg_token[0] || !c->tg_chat[0]) { ESP_LOGW(TAG, "Telegram の設定がない（next/provision.ps1）"); return; }
    uint8_t *jpg = nullptr;
    size_t len = 0;
    if (!devices_camera_jpeg(&jpg, &len)) { ESP_LOGW(TAG, "写真を撮れない"); return; }
    char head[512], url[128];
    int hn = snprintf(head, sizeof head,
                      "--%s\r\nContent-Disposition: form-data; name=\"chat_id\"\r\n\r\n%s\r\n"
                      "--%s\r\nContent-Disposition: form-data; name=\"caption\"\r\n\r\n%s\r\n"
                      "--%s\r\nContent-Disposition: form-data; name=\"photo\"; filename=\"sentry.jpg\"\r\n"
                      "Content-Type: image/jpeg\r\n\r\n",
                      BOUNDARY, c->tg_chat, BOUNDARY, job->caption, BOUNDARY);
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
        esp_http_client_write(h, (const char *)jpg, (int)len);
        esp_http_client_write(h, tail, tn);
        esp_http_client_fetch_headers(h);
        ESP_LOGI(TAG, "sendPhoto status=%d", esp_http_client_get_status_code(h));
    } else {
        ESP_LOGW(TAG, "sendPhoto に失敗: %s", esp_err_to_name(err));
    }
    esp_http_client_cleanup(h);
    free(jpg);
}

static void task(void *arg) {
    Job *job = (Job *)arg;
    send(job);
    free(job);
    vTaskDelete(nullptr);
}

void net_tg_send_photo(const char *caption) {
    Job *job = (Job *)calloc(1, sizeof(Job));
    if (!job) return;
    strncpy(job->caption, caption, sizeof job->caption - 1);
    if (xTaskCreate(task, "tg_send", 8192, job, 4, nullptr) != pdPASS) free(job);
}
