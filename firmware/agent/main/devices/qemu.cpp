#include "devices/devices.h"
#include "esp_err.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_qemu_rgb.h"
#include "esp_log.h"
#include "mu.h"

static const char *TAG = "dev";
static constexpr int kWidth = 320, kHeight = 240;  // CoreS3 の液晶と同じ大きさ

// QEMU の仮想液晶。draw_bitmap は写し終えてから戻るので、mu には送り終わりを知らせる口（io）を渡さない
void devices_init() {
    esp_lcd_panel_handle_t panel;
    esp_lcd_rgb_qemu_config_t cfg = {.width = kWidth, .height = kHeight, .bpp = RGB_QEMU_BPP_16};
    ESP_ERROR_CHECK(esp_lcd_new_rgb_qemu(&cfg, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    mu_config_t mc = {};   // 0 は mu の既定（スタック 8 KB）
    mc.panel = panel, mc.panel_kind = MU_PANEL_GRAM, mc.width = kWidth, mc.height = kHeight, mc.strip_rows = kBandRows;
    mc.task_core = 0, mc.task_prio = 1;
    ESP_ERROR_CHECK(mu_init(&mc));
}

void devices_display(bool on) { ESP_LOGI(TAG, "display=%d", on); }
void devices_camera(bool on) { ESP_LOGI(TAG, "camera=%d", on); }
// QEMU にはカメラ・サーボ・タッチ・電池がない
bool devices_battery(BatteryState *) { return false; }
size_t devices_camera_jpeg(uint8_t *) { return 0; }
bool devices_camera_gray(uint8_t *) { return false; }
void devices_servo(int, int, int) {}
int devices_servo_zero(int id) { return id == 1 ? 460 : 620; }
bool devices_touch(TouchSample *) { return false; }
void devices_echo_probe(int) {}
void devices_aec(bool) {}
