// 読み上げの辞書の値プール（poolz）を、ESP32-S3 の ROM に入っている tinfl で展開する。
// jdict.c（patches/sanotts.patch）が呼ぶ jdict_inflate の本体側。PC のテストでは test/host/inflate.zig が代わる。
// 展開の作業領域（約 11 KB）は最初の 1 回だけ取り、使い回す（PSRAM があればそちら）。1 つのタスクからだけ呼ぶ
#include "jdict.h"
#include "esp_heap_caps.h"
#include "miniz.h"

int jdict_inflate(uint8_t *dst, size_t dst_n, const uint8_t *src, size_t src_n)
{
    static tinfl_decompressor *inf;
    if (!inf && !(inf = heap_caps_malloc_prefer(sizeof *inf, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_8BIT)))
        return -1;
    tinfl_init(inf);
    size_t in = src_n, out = dst_n;
    tinfl_status st = tinfl_decompress(inf, src, &in, dst, dst, &out, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    return st == TINFL_STATUS_DONE ? (int)out : -1;
}
