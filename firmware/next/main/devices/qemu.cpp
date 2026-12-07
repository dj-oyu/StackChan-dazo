#include "devices/devices.h"
#include "esp_err.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_qemu_rgb.h"
#include "esp_log.h"

static const char *TAG = "dev";
static constexpr int kWidth = 320, kHeight = 240;  // CoreS3 の液晶と同じ大きさ
static esp_lcd_panel_handle_t s_panel;

static uint16_t s_band[kWidth * kBandRows];

uint16_t *devices_band() { return s_band; }
void devices_send_band(int y, uint16_t *px) {
    for (int i = 0; i < kWidth * kBandRows; i++) px[i] = __builtin_bswap16(px[i]);   // 帯は実機の液晶の順。仮想液晶は逆
    esp_lcd_panel_draw_bitmap(s_panel, 0, y, kWidth, y + kBandRows, px);
}

// QEMU の仮想液晶
void devices_init() {
    esp_lcd_rgb_qemu_config_t cfg = {.width = kWidth, .height = kHeight, .bpp = RGB_QEMU_BPP_16};
    ESP_ERROR_CHECK(esp_lcd_new_rgb_qemu(&cfg, &s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));
}

void devices_display(bool on) { ESP_LOGI(TAG, "display=%d", on); }
void devices_camera(bool on) { ESP_LOGI(TAG, "camera=%d", on); }
// QEMU にはカメラ・サーボ・タッチがない
size_t devices_camera_jpeg(uint8_t *) { return 0; }
bool devices_camera_gray(uint8_t *) { return false; }
void devices_servo(int, int, int) {}
int devices_servo_zero(int id) { return id == 1 ? 460 : 620; }
bool devices_touch(TouchSample *) { return false; }
void devices_echo_probe(int) {}
void devices_aec(bool) {}
