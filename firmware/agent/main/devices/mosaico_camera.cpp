#include "devices/devices.h"
#include "mosaico_pixels.h"
#include "mosaico_module_camera.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_jpeg_enc.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mbedtls/base64.h"
#include <cstdio>
#include <cstdlib>

namespace {
constexpr unsigned W = 320, H = 240;
constexpr char tag[] = "camera";
mosaico_camera_handle_t cam;
jpeg_enc_handle_t enc;
uint8_t *pixels;
bool streaming;
SemaphoreHandle_t lock() {
    static SemaphoreHandle_t m = xSemaphoreCreateMutex();
    return m;
}
void stop() {
    streaming = false;
    if (cam && mosaico_camera_del(cam) == ESP_OK) cam = nullptr;
    if (enc) jpeg_enc_close(enc);
    enc = nullptr;
    free(pixels);
    pixels = nullptr;
}
bool start() {
    if (streaming) return true;
    if (cam) stop();
    if (cam) return false;
    pixels = (uint8_t *)heap_caps_aligned_alloc(16, W * H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!pixels) return false;
    jpeg_enc_config_t cfg = DEFAULT_JPEG_ENC_CONFIG();
    cfg.width = W;
    cfg.height = H;
    cfg.src_type = JPEG_PIXEL_FORMAT_YCbYCr;
    cfg.subsampling = JPEG_SUBSAMPLE_420;
    cfg.quality = 75;
    if (jpeg_enc_open(&cfg, &enc) != JPEG_ERR_OK) { stop(); return false; }
    esp_err_t err = mosaico_camera_new(nullptr, &cam);
    if (!err) err = mosaico_camera_open(cam);
    if (!err) err = mosaico_camera_start_stream(cam);
    if (err) {
        ESP_LOGW(tag, "open: %s", esp_err_to_name(err));
        stop();
        return false;
    }
    streaming = true;
    return true;
}
bool frame() {
    if (!streaming) return false;
    mosaico_camera_frame_t f = {};
    esp_err_t err = mosaico_camera_get_frame(cam, &f);
    if (err) return false;
    bool ok = f.data && f.size && f.pixel_format == V4L2_PIX_FMT_UYVY &&
        esp_cache_msync((void *)f.data, f.size, ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_INVALIDATE) == ESP_OK &&
        camera_scale((const uint8_t *)f.data, f.size, f.width, f.height, f.bytes_per_line, pixels, W, H);
    if (!ok) ESP_LOGW(tag, "invalid frame %ux%u, %u bytes", (unsigned)f.width, (unsigned)f.height, (unsigned)f.size);
    return mosaico_camera_return_frame(cam, &f) == ESP_OK && ok;
}
size_t jpeg(uint8_t *out) {
    int n = 0;
    return frame() && jpeg_enc_process(enc, pixels, W * H * 2, out, kJpegMax, &n) == JPEG_ERR_OK &&
           n > 0 && (size_t)n <= kJpegMax ? n : 0;
}
}
void devices_camera(bool on) {
    if (!lock() || !xSemaphoreTake(lock(), portMAX_DELAY)) return;
    if (on) start(); else stop();
    xSemaphoreGive(lock());
}
size_t devices_camera_jpeg(uint8_t *out) {
    if (!out || !lock() || !xSemaphoreTake(lock(), pdMS_TO_TICKS(200))) return 0;
    size_t n = jpeg(out);
    xSemaphoreGive(lock());
    return n;
}
bool devices_camera_gray(uint8_t *out) {
    if (!out || !lock() || !xSemaphoreTake(lock(), pdMS_TO_TICKS(200))) return false;
    bool ok = frame();
    if (ok) camera_gray(pixels, W, H, out, kGrayW, kGrayH);
    xSemaphoreGive(lock());
    return ok;
}

// プレビューには JPEG と同じフレームを渡す。撮影後はカメラを止める。
static size_t mosaico_capture(uint8_t *out, uint8_t **preview) {
    size_t n = 0;
    if (out && lock() && xSemaphoreTake(lock(), 0)) {
        if (!streaming) {
            if (start()) {
                for (int i = 0; i < 3; ++i) if (!frame()) break;
                n = jpeg(out);
                if (n && preview) { *preview = pixels; pixels = nullptr; }
            }
            stop();
        }
        xSemaphoreGive(lock());
    }
    return n;
}

// USB の要求ごとに 1 枚。見張り中には割り込まず、USB 送信前にカメラを解放する。
void mosaico_snapshot() {
    auto *out = (uint8_t *)heap_caps_aligned_alloc(16, kJpegMax, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    size_t n = mosaico_capture(out, nullptr);
    if (!n) printf("cam: failed\n");
    else {
        printf("cam: jpeg %u %08lx\n", (unsigned)n, (unsigned long)esp_rom_crc32_le(0, out, n));
        constexpr char hex[] = "0123456789abcdef";
        for (size_t i = 0; i < n; i += 128) {
            char row[257];
            unsigned p = 0;
            for (size_t j = i; j < n && j < i + 128; ++j) {
                row[p++] = hex[out[j] >> 4];
                row[p++] = hex[out[j] & 15];
            }
            row[p] = 0;
            printf("cam: %04x %s\n", (unsigned)i, row);
            fflush(stdout);
            vTaskDelay(pdMS_TO_TICKS(5) + 1);
        }
        printf("cam: end\n");
    }
    fflush(stdout);
    free(out);
}

char *mosaico_photo(uint16_t **preview) {
    uint8_t *frame = nullptr;
    char *draft = nullptr;
    auto *out = (uint8_t *)heap_caps_aligned_alloc(16, kJpegMax, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    size_t n = out ? mosaico_capture(out, &frame) : 0;
    size_t cap = 4 * ((n + 2) / 3) + 1, used = 0;
    if (n) draft = (char *)heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    bool ok = draft && !mbedtls_base64_encode((unsigned char *)draft, cap, &used, out, n) && used == cap - 1;
    free(out);
    if (!ok) {
        free(frame);
        free(draft);
        return nullptr;
    }
    auto *rgb = (uint16_t *)frame;
    for (unsigned i = 0; i < W*H; i += 2) {
        auto *src = frame + i*2;
        uint16_t a = camera_rgb(src[0], src[1], src[3]), b = camera_rgb(src[2], src[1], src[3]);
        rgb[i] = a;
        rgb[i+1] = b;
    }
    *preview = rgb;
    return draft;
}
