#include "voice/voice.h"
#include "esp_log.h"
#include "sdkconfig.h"

static const char *TAG = "dev";

void voice_wakenet(bool on) { ESP_LOGI(TAG, "wakenet=%d", on); }
// Realtime（voice/realtime.cpp）は CoreS3 だけ（喋りながら聞くのに esp-sr のエコーキャンセルを使う。esp-sr は ESP32-S31 に対応していない）。
// 読み上げ（voice/tts.cpp）と文字起こし（voice/stt.cpp）は CoreS3 と ESP-Mosaico
#if CONFIG_SC_BOARD_QEMU || CONFIG_SC_BOARD_MOSAICO
void voice_realtime(bool on) { ESP_LOGI(TAG, "realtime=%d", on); }
int voice_rt_event() { return VRT_NONE; }
void voice_rt_barge() {}
float voice_rt_level() { return 0; }
#endif
#if CONFIG_SC_BOARD_QEMU
void voice_stt(bool on) { ESP_LOGI(TAG, "stt=%d", on); }
void voice_listen_init() {}
int voice_heard(char *, size_t) { return -1; }
int voice_listen_stage() { return 0; }
void voice_init() {}
void voice_tts(bool on) { ESP_LOGI(TAG, "tts=%d", on); }
bool voice_ready() { return false; }
bool voice_push(const char *) { return false; }
bool voice_busy() { return false; }
float voice_level() { return 0; }
bool voice_lips(float, float, FaceMouth *) { return false; }
bool voice_caption(char *out, size_t, float *frac) { return *out = 0, *frac = 0, false; }
bool voice_page(int *, int *) { return false; }
#endif
