// PC のテストのための代わり（cron.c の鍵）。タスクは 1 つなので、いつでも取れる
#pragma once
#include "freertos/FreeRTOS.h"

typedef int *SemaphoreHandle_t;
static inline SemaphoreHandle_t xSemaphoreCreateMutex(void) { static int m; return &m; }
#define xSemaphoreTake(m, ticks) ((void)(m), (void)(ticks), pdTRUE)
#define xSemaphoreGive(m) ((void)(m))
