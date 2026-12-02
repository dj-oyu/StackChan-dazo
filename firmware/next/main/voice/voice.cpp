#include "voice/voice.h"
#include "esp_log.h"

static const char *TAG = "dev";

void voice_wakenet(bool on) { ESP_LOGI(TAG, "wakenet=%d", on); }
void voice_realtime(bool on) { ESP_LOGI(TAG, "realtime=%d", on); }
void voice_tts(bool on) { ESP_LOGI(TAG, "tts=%d", on); }
void voice_stt(bool on) { ESP_LOGI(TAG, "stt=%d", on); }
