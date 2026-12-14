// PC のテストのための代わり（zclaw.c の置き場）。中身は agent_test.c にあり、確保の回数を数える
#pragma once
#include <stddef.h>
#define MALLOC_CAP_SPIRAM 0U
#define MALLOC_CAP_8BIT 1U
#define MALLOC_CAP_DEFAULT 2U
void *heap_caps_calloc(size_t n, size_t size, unsigned caps);
void *heap_caps_aligned_alloc(size_t align, size_t size, unsigned caps);
#ifdef __cplusplus
extern "C"
#endif
void *heap_caps_malloc_prefer(size_t size, size_t num, ...);
