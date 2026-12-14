#pragma once

#include <stdlib.h>
#include "esp_heap_caps.h"

// Prefer PSRAM for objects, timers, labels and glyphs.
static inline void *mu_calloc(size_t n, size_t size)
{
    void *p = heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM);
    return p ? p : calloc(n, size);
}

static inline void *mu_malloc(size_t size)
{
    void *p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    return p ? p : malloc(size);
}
