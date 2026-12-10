// mu の測りもの。場面ごとに枚数を決めて描き、mu の frame hook の時間・メモリ・最後の絵の CRC を「MU_SUITE {JSON}」の 1 行で出す。
// 液晶の代わりに、帯を PSRAM の写し絵に写すだけの panel を mu に渡す（帯の大きさと送り方は実機と同じ GRAM の道）。
// 起動すると「MU_SUITE_READY」を出し、UART0 から「core N」を 3 秒待つ（mu のタスクのコア。既定 1。S31 は 1 だけが PIE を持つ）
#include <stdio.h>
#include <string.h>
#include <algorithm>
#include <atomic>
#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_interface.h"
#include "esp_partition.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "face3d.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mu.h"
extern "C" {
#include "mu_debug.h"   // C の見出しだが extern "C" がない
}

#if CONFIG_IDF_TARGET_ESP32S31
static constexpr int W = 480, H = 480, kStrip = 8, kAlign = 2, kPx = 30;   // ESP-Mosaico（CO5300。帯は 8 行まで）
static const char *kChip = "esp32s31";
#else
static constexpr int W = 320, H = 240, kStrip = 10, kAlign = 1, kPx = 20;  // CoreS3（ILI9342C）
static const char *kChip = "esp32s3";
#endif
static_assert(W == kFaceW && H == kFaceH, "face3d は液晶の大きさで描く");

// ---------- 液晶の代わり: 帯を写し絵に写す（io なし: draw_bitmap が返れば送り終えている） ----------
static uint16_t *s_shadow;
static esp_err_t null_draw(esp_lcd_panel_t *, int x0, int y0, int x1, int y1, const void *px) {
    for (int y = y0; y < y1; y++) memcpy(s_shadow + y * W + x0, (const uint16_t *)px + (y - y0) * (x1 - x0), (x1 - x0) * 2);
    return ESP_OK;
}
static esp_lcd_panel_t s_panel = {};

// ---------- 1 枚ごとの時間（mu のタスクで呼ばれる） ----------
struct Acc { int n; uint32_t first, sum, lo, hi, render, px; };
static Acc s_acc;
static std::atomic<int> s_frames;
static void on_frame(const mu_frame_stats_t *f, void *) {
    Acc &a = s_acc;
    if (a.n == 0) a.first = f->total_us;
    else a.sum += f->total_us, a.lo = std::min(a.lo, f->total_us), a.hi = std::max(a.hi, f->total_us);
    a.n++, a.render += f->render_us, a.px += f->px;
    s_frames++;
}

// ---------- 場面 ----------
static mu_font_t s_font;
static int s_i;   // 何枚目か（描く関数が色や形を変えるのに使う）
static mu_obj_t *s_obj, *s_label;
static const uint32_t kColors[] = {0x10151d, 0x2f6fdb, 0xe6ebf2, 0xa8562a};
static const char *kText[] = {
    "スタックチャンは、机の上で話しかけると答えてくれる小さなロボットです。字幕は句読点で区切り、声より少し先に出します。",
    "The quick brown fox jumps over the lazy dog. 0123456789 — 日本語と English が混ざった文も、禁則を守って折り返す。"};

static void draw_fill(mu_obj_t *, const mu_dc_t *dc, const mu_area_t *a) { mu_fill(dc, a, MU_RGB(kColors[s_i % 4])); }
static void draw_vgrad(mu_obj_t *, const mu_dc_t *dc, const mu_area_t *a) {
    mu_fill_vgrad(dc, a, kColors[s_i % 4], kColors[(s_i + 1) % 4]);
}
static void draw_rrect(mu_obj_t *, const mu_dc_t *dc, const mu_area_t *a) {
    mu_fill(dc, a, MU_RGB(0x10151d));
    const int cw = W / 4, ch = H / 3;
    for (int k = 0; k < 12; k++) {
        const mu_area_t r = mu_rect(a->x1 + (k % 4) * cw + 4, a->y1 + (k / 4) * ch + 4, cw - 8, ch - 8);
        mu_rrect(dc, &r, 6 + (k + s_i) % 4 * 6, kColors[k % 4], kColors[(k + s_i) % 4]);
        mu_rrect_border(dc, &r, 6 + (k + s_i) % 4 * 6, 2, MU_RGB(0x8fb8ff));
    }
}
static void draw_blend(mu_obj_t *, const mu_dc_t *dc, const mu_area_t *a) {
    mu_fill_vgrad(dc, a, 0x2b3a67, 0x9b7bb8);
    for (int k = 0; k < 8; k++) {
        const mu_area_t r = mu_rect(a->x1 + (k * W / 10 + s_i * 3) % (W / 2), a->y1 + k * H / 10, W / 2, H / 4);
        mu_fill_opa(dc, &r, MU_RGB(kColors[k % 4]), 96 + k * 16);
    }
}
static FaceInput s_face;
static void draw_face(mu_obj_t *, const mu_dc_t *dc, const mu_area_t *) {
    face3d_band(dc->buf_area.y1, mu_h(&dc->buf_area), dc->buf);
}

static void make_full(mu_obj_t *scr, mu_draw_cb_t draw) {
    s_obj = mu_obj_create(scr, 0, 0, W, H);
    s_obj->draw = draw, s_obj->flags |= MU_OPAQUE;
}
static void step_invalidate() { mu_obj_invalidate(s_obj); }
static void setup_text(mu_obj_t *scr) {
    make_full(scr, draw_fill);
    s_label = mu_label_create(scr, 8, 8, W - 16, s_font, 0xe6ebf2);
    mu_label_set_text(s_label, kText[0]);
}
static void step_text_color() { mu_label_set_color(s_label, kColors[(s_i + 2) % 4] | 0x404040); }
static void step_text_layout() { mu_label_set_text(s_label, kText[s_i % 2]); }
static void setup_face(bool hood) {
    face3d_init();
    s_face = {};
    s_face.battery = 1, s_face.hood = hood, s_face.gesture = hood ? GESTURE_WAVE : GESTURE_NONE;
}
static void step_face() {
    s_face.emotion = (FaceEmotion)(s_i / 10 % FACE_EMOTIONS), s_face.yaw = 0.3f * ((s_i % 20) / 10.0f - 1);
    face3d_update(s_face, 1 / 30.0f);   // 決まった刻みで進める（絵の CRC が毎回同じになる）
    mu_obj_invalidate(s_obj);
}
static void setup_partial(mu_obj_t *scr) {
    make_full(scr, draw_fill);
    s_label = mu_obj_create(scr, 0, H / 2 - 20, 40, 40);
    s_label->draw = [](mu_obj_t *, const mu_dc_t *dc, const mu_area_t *a) { mu_rrect(dc, a, 10, 0x8fb8ff, 0x2f6fdb); };
}
static void step_partial() { mu_obj_set_pos(s_label, (s_i * 7) % (W - 40), H / 2 - 20 + (s_i % 10) * 2); }

struct Scene { const char *name; int frames; void (*setup)(mu_obj_t *); void (*step)(); };
static const Scene kScenes[] = {
    {"fill", 30, [](mu_obj_t *s) { make_full(s, draw_fill); }, step_invalidate},
    {"vgrad", 30, [](mu_obj_t *s) { make_full(s, draw_vgrad); }, step_invalidate},
    {"rrect", 30, [](mu_obj_t *s) { make_full(s, draw_rrect); }, step_invalidate},
    {"blend", 30, [](mu_obj_t *s) { make_full(s, draw_blend); }, step_invalidate},
    {"text", 30, setup_text, step_text_color},
    {"text_layout", 30, setup_text, step_text_layout},
    {"partial", 60, setup_partial, step_partial},
    {"face", 60, [](mu_obj_t *s) { setup_face(false); make_full(s, draw_face); }, step_face},
    {"face_hood_hands", 60, [](mu_obj_t *s) { setup_face(true); make_full(s, draw_face); }, step_face},
};

static bool wait_frames(int n) {   // mu のタスクが n 枚目を描き終えるまで（2 秒で諦める）
    for (int t = 0; s_frames < n; t++) {
        if (t > 2000) return false;
        vTaskDelay(1);
    }
    return true;
}

static int read_core() {
    uart_driver_install(UART_NUM_0, 256, 0, 0, nullptr, 0);
    printf("MU_SUITE_READY\n"), fflush(stdout);
    char line[32] = {};
    int n = 0;
    for (int64_t end = esp_timer_get_time() + 3000000; esp_timer_get_time() < end && n < (int)sizeof line - 1;) {
        if (uart_read_bytes(UART_NUM_0, line + n, 1, pdMS_TO_TICKS(50)) == 1 && line[n++] == '\n') break;
    }
    int core = 1;
    sscanf(line, "core %d", &core);
    return core == 0 ? 0 : 1;
}

extern "C" void app_main() {
    const int core = read_core();
    const size_t int0 = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    s_shadow = (uint16_t *)heap_caps_calloc(W * H, 2, MALLOC_CAP_SPIRAM);
    s_panel.draw_bitmap = null_draw;
    mu_config_t mc = MU_CONFIG_DEFAULT();
    mc.panel = &s_panel, mc.panel_kind = MU_PANEL_GRAM, mc.width = W, mc.height = H;
    mc.strip_rows = kStrip, mc.align = kAlign, mc.swap_bytes = true, mc.task_core = core;
    ESP_ERROR_CHECK(mu_init(&mc));
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "font");
    const void *ttf;
    esp_partition_mmap_handle_t h;
    ESP_ERROR_CHECK(p ? esp_partition_mmap(p, 0, p->size, ESP_PARTITION_MMAP_DATA, &ttf, &h) : ESP_ERR_NOT_FOUND);
    mu_lock(-1);
    ESP_ERROR_CHECK(mu_font_add((const uint8_t *)ttf, p->size, kPx, &s_font));
    mu_add_frame_hook(on_frame, nullptr);
    mu_unlock();
    for (const Scene &sc : kScenes) {
        mu_lock(-1);
        mu_obj_t *old = mu_screen_active(), *scr = mu_screen_create();
        s_i = 0, s_acc = {0, 0, 0, UINT32_MAX, 0, 0, 0}, s_frames = 0;
        sc.setup(scr);
        if (sc.step == step_face) step_face();
        mu_screen_load(scr);
        if (old) mu_obj_delete(old);
        mu_unlock();
        bool ok = wait_frames(1);
        for (s_i = 1; ok && s_i < sc.frames; s_i++) {
            mu_lock(-1);
            sc.step();
            mu_unlock();
            ok = wait_frames(s_i + 1);
        }
        const Acc a = s_acc;
        const int warm = std::max(a.n - 1, 1);
        printf("MU_SUITE {\"chip\":\"%s\",\"core\":%d,\"scene\":\"%s\",\"ok\":%s,\"frames\":%d,\"first_us\":%lu,\"avg_us\":%lu,"
               "\"min_us\":%lu,\"max_us\":%lu,\"render_avg_us\":%lu,\"px_avg\":%lu,\"crc\":\"%08lx\"}\n",
               kChip, core, sc.name, ok ? "true" : "false", a.n, (unsigned long)a.first, (unsigned long)(a.sum / warm),
               (unsigned long)(a.n > 1 ? a.lo : a.first), (unsigned long)(a.n > 1 ? a.hi : a.first),
               (unsigned long)(a.render / std::max(a.n, 1)), (unsigned long)(a.px / std::max(a.n, 1)),
               (unsigned long)esp_rom_crc32_le(0, (const uint8_t *)s_shadow, W * H * 2));
    }
    uint32_t glyphs, bytes, misses;
    mu_font_stats(&glyphs, &bytes, &misses);
    TaskHandle_t mu = xTaskGetHandle("mu");
    printf("MU_SUITE_DONE {\"chip\":\"%s\",\"core\":%d,\"internal_free_before_mu\":%u,\"internal_free\":%u,\"internal_min\":%u,"
           "\"psram_free\":%u,\"mu_stack_free\":%u,\"glyphs\":%lu,\"glyph_bytes\":%lu}\n",
           kChip, core, (unsigned)int0, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
           mu ? (unsigned)uxTaskGetStackHighWaterMark(mu) : 0u, (unsigned long)glyphs, (unsigned long)bytes);
    printf("MU_SUITE_END\n");   // esp-emu はこれを見て止まる（見た所で切るので、前の行を書き終えてから）
    fflush(stdout);
}
