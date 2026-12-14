// PC のテストのための代わり。zclaw の PC のテスト用のもの（agent/zclaw/test/host）に、zclaw.c が使う分を足す
#pragma once
#include_next "esp_log.h"
#define ESP_LOG_ERROR 1
#define ESP_LOG_WARN 2
#define esp_log_level_set(tag, level) ((void)(tag), (void)(level))
