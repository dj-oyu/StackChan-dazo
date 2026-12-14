// PC のテストのための代わり。zclaw の PC のテスト用のもの（agent/zclaw/test/host）に、agent.c（パッチ後）が使う分を足す。
// 中身は agent_test.c にある
#pragma once
#include_next "freertos/task.h"

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t priority, TaskHandle_t *out, BaseType_t core);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t ticks);
BaseType_t xTaskNotifyGive(TaskHandle_t task);
