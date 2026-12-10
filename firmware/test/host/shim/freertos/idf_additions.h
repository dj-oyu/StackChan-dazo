// PC のテストのための代わり（zclaw.c のキュー）。PSRAM はないので、ふつうのキューにする
#pragma once
#include "freertos/queue.h"
#define xQueueCreateWithCaps(length, size, caps) xQueueCreate((length), (size))
