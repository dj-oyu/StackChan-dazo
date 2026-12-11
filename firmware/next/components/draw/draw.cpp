#include "draw.h"
#include <atomic>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "drawing.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"

static const char *TAG = "draw";
static constexpr size_t kIrMax = IR_MAX_BUFFER_BYTES, kPktMax = kIrMax + sizeof(ir_packet_header_t), kB64Max = (kPktMax + 2) / 3 * 4 + 1;
static constexpr size_t kPicMax = 64 * 1024;
static constexpr int64_t kLinkUs = 3000 * 1000, kResendUs = 2500 * 1000, kAskUs = 500 * 1000, kShotUs = 12 * 1000 * 1000;
static constexpr int kTickMs = 33;

// 置き場は全部 PSRAM に、画面が初めてつながったときに 1 回だけ取る
struct Store {
    Drawing now, next;                // 今の絵と、読んでいる途中の絵（だめなら今の絵を残す）
    uint8_t ir[2][kIrMax], pkt[kPktMax];
    char b64[kB64Max], text[kSvgMax], pic[kPicMax];
    svg_ttf_font_t font;
};
static Store *s;
static bool s_font;                   // 画面の字と同じ区画 font を、<text> にも使う
static SemaphoreHandle_t s_lock;      // s->now と s_have
static struct { js_val input; char *why; size_t n; bool ok; } s_job;   // draw_show から絵のタスクへ渡す仕事
static TaskHandle_t s_task;
static SemaphoreHandle_t s_done;      // s_job が終わった
static int s_have;                    // 今の絵の番目（1, 2, …）。なければ 0
static int64_t s_start;               // 動きの始まり
static std::atomic<uint32_t> s_id;    // 今の絵の番号。まだ送っていなければ 0
static std::atomic<uint32_t> s_shown; // 相手が映している絵
static std::atomic<int> s_width, s_height;   // 相手の画面の大きさ
static std::atomic<int64_t> s_heard;  // 最後に svglink が来た時刻。0 は、まだ来ていない

static DrawPicture s_pic;             // 今の絵の写真。ここからの 3 つは、主のタスクだけが使う
static DrawShot s_shot = SHOT_NONE;
static int64_t s_asked;               // 最後に頼んだ時刻

static bool linked() {
    const int64_t at = s_heard;
    return at && esp_timer_get_time() - at < kLinkUs;
}

static uint32_t send(ir_packet_type_t type, const void *payload, size_t n) {   // 送ったパケットの crc32
    const size_t len = ir_packet_pack(s->pkt, kPktMax, type, 0, (const uint8_t *)payload, n);
    size_t out = 0;
    if (!len || mbedtls_base64_encode((unsigned char *)s->b64, kB64Max, &out, s->pkt, len)) return 0;
    printf("{\"svg\":\"%s\"}\n", s->b64);
    ir_packet_header_t h;
    memcpy(&h, s->pkt, sizeof h);
    return h.crc32;
}

static void send_moves(float t) {
    for (int i = 0; i < s->now.moves; i++) {
        ir_node_xform_payload_t p = {s->now.move[i].node, 0, drawing_at(s->now.move[i], t)};
        send(IR_PKT_NODE_XFORM, &p, sizeof p);
    }
}

static void task(void *) {
    int sent = 0;
    uint32_t id = 0;
    int64_t sent_at = 0;
    for (;;) {
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(kTickMs))) {
            uint8_t *free_ir = s->now.svg.out_buf == s->ir[0] ? s->ir[1] : s->ir[0];
            s_job.ok = drawing_read(s->next, s_job.input, s_font ? &s->font : nullptr, free_ir, kIrMax, s->text, s_job.why, s_job.n);
            xSemaphoreGive(s_done);
        }
        if (!linked()) { sent = 0; continue; }
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const int64_t now = esp_timer_get_time();
        const float t = (float)((now - s_start) % (3600LL * 1000000)) * 1e-6f;   // 1 時間で折り返す（float の細かさを保つ）
        if (s_have && (sent != s_have || (s_shown != id && now - sent_at > kResendUs))) {
            id = send(IR_PKT_SCENE_FULL, s->now.svg.out_buf, s->now.svg.out_len);
            send_moves(t);
            send(IR_PKT_FRAME_COMMIT, nullptr, 0);
            fflush(stdout);
            sent = s_have, sent_at = esp_timer_get_time(), s_id = id;
            ESP_LOGI(TAG, "絵を送った（IR %u B、動き %d 個、%d ms）", (unsigned)s->now.svg.out_len, s->now.moves, (int)((sent_at - now) / 1000));
        } else if (s_have && s->now.moves) {
            send_moves(t);
            fflush(stdout);
        }
        xSemaphoreGive(s_lock);
    }
}

static void link_up(const char *line) {
    unsigned shown;
    int w, h;
    if (sscanf(line, "svglink %u %d %d", &shown, &w, &h) != 3 || w <= 0 || h <= 0) return;   // 大きさを名乗らない相手には出さない
    if (!s) {
        if (!s_lock) s_lock = xSemaphoreCreateMutex();
        if (!s_done) s_done = xSemaphoreCreateBinary();
        s = (Store *)heap_caps_calloc(1, sizeof *s, MALLOC_CAP_SPIRAM);
        // flash に書かないので、スタックは PSRAM でよい。声（コア 1）を待たせないよう、低い優先度で動かす
        // SVG の変換もここでする。use の入れ子がいちばん深いと、スタックを 22 KB 使う（主のタスクは 12 KB）
        if (!s || !s_lock || !s_done || xTaskCreatePinnedToCoreWithCaps(task, "draw", 32768, nullptr, 2, &s_task, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
            ESP_LOGE(TAG, "絵の置き場を取れない");
            heap_caps_free(s);
            s = nullptr;
            return;
        }
        const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "font");
        const void *ttf;
        esp_partition_mmap_handle_t handle;
        s_font = p && esp_partition_mmap(p, 0, p->size, ESP_PARTITION_MMAP_DATA, &ttf, &handle) == ESP_OK && svg_ttf_open(&s->font, (const uint8_t *)ttf, p->size);
        ESP_LOGI(TAG, "絵の画面がつながった（%d×%d、PSRAM %u KB）", w, h, (unsigned)(sizeof *s / 1024));
    }
    s_width = w, s_height = h;
    s_shown = shown;
    s_heard = esp_timer_get_time();
}

void draw_screen(int *w, int *h) {
    const bool on = linked();
    *w = on ? (int)s_width : 0;
    *h = on ? (int)s_height : 0;
}

DrawResult draw_show(js_val input, char *why, size_t n) {
    if (!linked()) return snprintf(why, n, "絵の画面がつながっていないので、絵は出せない。"), DRAW_NO_SCREEN;
    const int64_t t0 = esp_timer_get_time();
    s_job = {input, why, n, false};
    xTaskNotifyGive(s_task);
    xSemaphoreTake(s_done, portMAX_DELAY);
    if (!s_job.ok) return DRAW_BAD;
    ESP_LOGI(TAG, "SVG %u 字 → IR %u B（%d ms）", (unsigned)strlen(s->text), (unsigned)s->next.svg.out_len, (int)((esp_timer_get_time() - t0) / 1000));
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s->now = s->next;
    s_have++;
    s_id = 0;
    s_start = esp_timer_get_time();
    xSemaphoreGive(s_lock);
    s_pic = {s->pic, kPicMax, 0, 0, 0};
    s_shot = SHOT_WAIT;
    s_asked = 0;
    return DRAW_OK;
}

static void ask() {   // 写真の続きを頼む
    printf("{\"shot\":%u}\n", (unsigned)s_pic.len);
    fflush(stdout);
    s_asked = esp_timer_get_time();
}

DrawShot draw_shot(const char **jpeg, size_t *n) {
    const int64_t now = esp_timer_get_time();
    if (s_shot == SHOT_WAIT) {
        if (!linked() || now - s_start > kShotUs) s_shot = SHOT_NONE;
        else if (s_id && s_shown == s_id && now - s_asked > kAskUs) ask();   // 映ってから撮る。返事が来なければ、また頼む
    }
    *jpeg = s_pic.text;
    *n = s_pic.len;
    return s_shot;
}

static void shot_line(const char *line) {
    if (s_shot != SHOT_WAIT) return;
    const PictureStep step = picture_take(s_pic, line);
    if (step == PICTURE_MORE) ask();
    if (step == PICTURE_NONE) s_shot = SHOT_NONE;
    if (step != PICTURE_DONE) return;
    s_shot = SHOT_OK;
    ESP_LOGI(TAG, "画面の写真が届いた（base64 で %u 字、絵を出してから %d ms）", (unsigned)s_pic.len, (int)((esp_timer_get_time() - s_start) / 1000));
}

bool draw_command(const char *line) {
    if (strncmp(line, "svglink ", 8) == 0) return link_up(line), true;
    if (strncmp(line, "svgshot ", 8) == 0) return shot_line(line), true;
    if (strcmp(line, "drawshot") == 0) {
        const char *jpeg;
        size_t len;
        const DrawShot shot = draw_shot(&jpeg, &len);
        return printf("{\"drawshot\":%d,\"len\":%u}\n", (int)shot, (unsigned)len), true;
    }
    if (strncmp(line, "draw ", 5) != 0) return false;
    alignas(16) static char json[512];   // jscan の 4.7
    char why[160];
    snprintf(json, sizeof json, "%s", line + 5);
    const DrawResult r = draw_show(js_parse(json, strlen(json)), why, sizeof why);
    printf("{\"draw\":%d}\n", (int)r);
    ESP_LOGI(TAG, "draw: %d %s", (int)r, why);
    return true;
}
