#include "voice/voice.h"
#include "esp_log.h"
#include "sdkconfig.h"

static const char *TAG = "dev";

void voice_wakenet(bool on) { ESP_LOGI(TAG, "wakenet=%d", on); }
void voice_realtime(bool on) { ESP_LOGI(TAG, "realtime=%d", on); }
void voice_stt(bool on) { ESP_LOGI(TAG, "stt=%d", on); }
#if CONFIG_SC_BOARD_QEMU   // 読み上げは実機だけ（voice/tts.cpp）
void voice_init() {}
void voice_tts(bool on) { ESP_LOGI(TAG, "tts=%d", on); }
bool voice_ready() { return false; }
bool voice_push(const char *) { return false; }
bool voice_busy() { return false; }
float voice_level() { return 0; }
#endif
