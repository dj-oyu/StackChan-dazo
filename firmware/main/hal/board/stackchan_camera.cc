#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/param.h>
#include <unistd.h>
#include <errno.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <esp_task_wdt.h>
#include <cstdio>
#include <cstring>
#include <mbedtls/base64.h>

#include "esp_imgfx_color_convert.h"
#include "esp_video_device.h"
#include "esp_video_init.h"
#include "linux/videodev2.h"

#include "board.h"
#include "display.h"
#include "stackchan_camera.h"
#include "esp_jpeg_common.h"
#include "jpg/image_to_jpeg.h"
#include "jpg/jpeg_to_image.h"
#include "lvgl_display.h"
#include "mcp_server.h"
#include "system_info.h"

// #include "application.h"
// #include "audio_service.h"
#include <hal/board/hal_bridge.h>
#include "assets/assets.h"

#ifdef CONFIG_XIAOZHI_ENABLE_CAMERA_DEBUG_MODE
#undef LOG_LOCAL_LEVEL
#define LOG_LOCAL_LEVEL MAX(CONFIG_LOG_DEFAULT_LEVEL, ESP_LOG_DEBUG)
#endif                // CONFIG_XIAOZHI_ENABLE_CAMERA_DEBUG_MODE
#include <esp_log.h>  // should be after LOCAL_LOG_LEVEL definition

#ifdef CONFIG_XIAOZHI_ENABLE_ROTATE_CAMERA_IMAGE
#ifdef CONFIG_IDF_TARGET_ESP32P4
#include "driver/ppa.h"
#if defined(CONFIG_XIAOZHI_CAMERA_IMAGE_ROTATION_ANGLE_90)
#define IMAGE_ROTATION_ANGLE (PPA_SRM_ROTATION_ANGLE_270)
#elif defined(CONFIG_XIAOZHI_CAMERA_IMAGE_ROTATION_ANGLE_270)
#define IMAGE_ROTATION_ANGLE (PPA_SRM_ROTATION_ANGLE_90)
#else
#error "CONFIG_XIAOZHI_CAMERA_IMAGE_ROTATION_ANGLE is not set"
#endif  // angle
#else   // target
#include "esp_imgfx_rotate.h"
#if defined(CONFIG_XIAOZHI_CAMERA_IMAGE_ROTATION_ANGLE_90)
#define IMAGE_ROTATION_ANGLE (90)
#elif defined(CONFIG_XIAOZHI_CAMERA_IMAGE_ROTATION_ANGLE_270)
#define IMAGE_ROTATION_ANGLE (270)
#else
#error "CONFIG_XIAOZHI_CAMERA_IMAGE_ROTATION_ANGLE is not set"
#endif  // angle
#endif  // target
#endif  // CONFIG_XIAOZHI_ENABLE_ROTATE_CAMERA_IMAGE

#define TAG "StackChanCamera"

#if defined(CONFIG_CAMERA_SENSOR_SWAP_PIXEL_BYTE_ORDER) || defined(CONFIG_XIAOZHI_ENABLE_CAMERA_ENDIANNESS_SWAP)
#warning \
    "CAMERA_SENSOR_SWAP_PIXEL_BYTE_ORDER or CONFIG_XIAOZHI_ENABLE_CAMERA_ENDIANNESS_SWAP is enabled, which may cause image corruption in YUV422 format!"
#endif

#if CONFIG_XIAOZHI_ENABLE_CAMERA_DEBUG_MODE
#define CAM_PRINT_FOURCC(pixelformat)       \
    char fourcc[5];                         \
    fourcc[0] = pixelformat & 0xFF;         \
    fourcc[1] = (pixelformat >> 8) & 0xFF;  \
    fourcc[2] = (pixelformat >> 16) & 0xFF; \
    fourcc[3] = (pixelformat >> 24) & 0xFF; \
    fourcc[4] = '\0';                       \
    ESP_LOGD(TAG, "FOURCC: '%c%c%c%c'", fourcc[0], fourcc[1], fourcc[2], fourcc[3]);

// for compatibility with old esp_video version
#ifndef MAP_FAILED
#define MAP_FAILED nullptr
#endif

__attribute__((weak)) esp_err_t esp_video_deinit(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}
// end of for compatibility with old esp_video version

static void log_available_video_devices()
{
    for (int i = 0; i < 50; i++) {
        char path[16];
        snprintf(path, sizeof(path), "/dev/video%d", i);
        int fd = open(path, O_RDONLY);
        if (fd >= 0) {
            ESP_LOGD(TAG, "found video device: %s", path);
            close(fd);
        }
    }
}
#else
#define CAM_PRINT_FOURCC(pixelformat) (void)0;
#endif  // CONFIG_XIAOZHI_ENABLE_CAMERA_DEBUG_MODE

StackChanCamera::StackChanCamera(const esp_video_init_config_t& config)
{
    if (esp_video_init(&config) != ESP_OK) {
        ESP_LOGE(TAG, "esp_video_init failed");
        return;
    }

#ifdef CONFIG_XIAOZHI_ENABLE_CAMERA_DEBUG_MODE
    esp_log_level_set(TAG, ESP_LOG_DEBUG);
#endif  // CONFIG_XIAOZHI_ENABLE_CAMERA_DEBUG_MODE

    const char* video_device_name = nullptr;

    if (false) { /* 用于构建 else if */
    }
#if CONFIG_ESP_VIDEO_ENABLE_MIPI_CSI_VIDEO_DEVICE
    else if (config.csi != nullptr) {
        video_device_name = ESP_VIDEO_MIPI_CSI_DEVICE_NAME;
    }
#endif
#if CONFIG_ESP_VIDEO_ENABLE_DVP_VIDEO_DEVICE
    else if (config.dvp != nullptr) {
        video_device_name = ESP_VIDEO_DVP_DEVICE_NAME;
    }
#endif
#if CONFIG_ESP_VIDEO_ENABLE_HW_JPEG_VIDEO_DEVICE
    else if (config.jpeg != nullptr) {
        video_device_name = ESP_VIDEO_JPEG_DEVICE_NAME;
    }
#endif
#if CONFIG_ESP_VIDEO_ENABLE_SPI_VIDEO_DEVICE
    else if (config.spi != nullptr) {
        video_device_name = ESP_VIDEO_SPI_DEVICE_NAME;
    }
#endif
#if CONFIG_ESP_VIDEO_ENABLE_USB_UVC_VIDEO_DEVICE
    else if (config.usb_uvc != nullptr) {
        video_device_name = ESP_VIDEO_USB_UVC_DEVICE_NAME(0);
    }
#endif

    if (video_device_name == nullptr) {
        ESP_LOGE(TAG, "no video device is enabled");
        return;
    }

    video_fd_ = open(video_device_name, O_RDWR);

    if (video_fd_ < 0) {
        ESP_LOGE(TAG, "open %s failed, errno=%d(%s)", video_device_name, errno, strerror(errno));
#if CONFIG_XIAOZHI_ENABLE_CAMERA_DEBUG_MODE
        log_available_video_devices();
#endif  // CONFIG_XIAOZHI_ENABLE_CAMERA_DEBUG_MODE
        return;
    }

    struct v4l2_capability cap = {};
    if (ioctl(video_fd_, VIDIOC_QUERYCAP, &cap) != 0) {
        ESP_LOGE(TAG, "VIDIOC_QUERYCAP failed, errno=%d(%s)", errno, strerror(errno));
        close(video_fd_);
        video_fd_ = -1;
        return;
    }

    ESP_LOGD(
        TAG,
        "VIDIOC_QUERYCAP: driver=%s, card=%s, bus_info=%s, version=0x%08lx, capabilities=0x%08lx, device_caps=0x%08lx",
        cap.driver, cap.card, cap.bus_info, cap.version, cap.capabilities, cap.device_caps);

    struct v4l2_format format = {};
    format.type               = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(video_fd_, VIDIOC_G_FMT, &format) != 0) {
        ESP_LOGE(TAG, "VIDIOC_G_FMT failed, errno=%d(%s)", errno, strerror(errno));
        close(video_fd_);
        video_fd_ = -1;
        return;
    }
    ESP_LOGD(TAG, "VIDIOC_G_FMT: pixelformat=0x%08lx, width=%ld, height=%ld", format.fmt.pix.pixelformat,
             format.fmt.pix.width, format.fmt.pix.height);
    CAM_PRINT_FOURCC(format.fmt.pix.pixelformat);

    struct v4l2_format setformat = {};
    setformat.type               = V4L2_BUF_TYPE_VIDEO_CAPTURE;
#ifdef CONFIG_XIAOZHI_ENABLE_ROTATE_CAMERA_IMAGE
    sensor_width_  = format.fmt.pix.width;
    sensor_height_ = format.fmt.pix.height;
#endif  // CONFIG_XIAOZHI_ENABLE_ROTATE_CAMERA_IMAGE
    setformat.fmt.pix.width  = format.fmt.pix.width;
    setformat.fmt.pix.height = format.fmt.pix.height;

    struct v4l2_fmtdesc fmtdesc = {};
    fmtdesc.type                = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmtdesc.index               = 0;
    uint32_t best_fmt           = 0;
    int best_rank               = 1 << 30;  // large number

    // Current esp_video reports this GC0308 path as YUV422P, but the delivered
    // packed stream is YUYV. Normalize that once at ingest, then trust frame_.format.
#if defined(CONFIG_XIAOZHI_ENABLE_ROTATE_CAMERA_IMAGE) && defined(CONFIG_SOC_PPA_SUPPORTED)
    auto get_rank = [](uint32_t fmt) -> int {
        switch (fmt) {
            case V4L2_PIX_FMT_RGB24:
                return 0;
            case V4L2_PIX_FMT_RGB565:
                return 1;
            case V4L2_PIX_FMT_YUYV:
                return 2;
#ifdef CONFIG_XIAOZHI_ENABLE_HARDWARE_JPEG_ENCODER
            case V4L2_PIX_FMT_YUV420:  // 软件 JPEG 编码器不支持 YUV420 格式
                return 3;
#endif  // CONFIG_XIAOZHI_ENABLE_HARDWARE_JPEG_ENCODER
            case V4L2_PIX_FMT_GREY:
            case V4L2_PIX_FMT_YUV422P:
            default:
                return 1 << 29;  // unsupported
        }
    };
#else
    auto get_rank = [](uint32_t fmt) -> int {
        switch (fmt) {
            case V4L2_PIX_FMT_RGB565:
                return 9;
            case V4L2_PIX_FMT_YUYV:
                return 10;
            case V4L2_PIX_FMT_YUV422P:
                return 11;
            case V4L2_PIX_FMT_RGB24:
                return 12;
#ifdef CONFIG_XIAOZHI_ENABLE_HARDWARE_JPEG_ENCODER
            case V4L2_PIX_FMT_YUV420:
                return 13;
#endif  // CONFIG_XIAOZHI_ENABLE_HARDWARE_JPEG_ENCODER
#ifdef CONFIG_XIAOZHI_CAMERA_ALLOW_JPEG_INPUT
            case V4L2_PIX_FMT_JPEG:
                return 5;
#endif  // CONFIG_XIAOZHI_CAMERA_ALLOW_JPEG_INPUT
            case V4L2_PIX_FMT_GREY:
                return 20;
            default:
                return 1 << 29;  // unsupported
        }
    };
#endif
    while (ioctl(video_fd_, VIDIOC_ENUM_FMT, &fmtdesc) == 0) {
        ESP_LOGD(TAG, "VIDIOC_ENUM_FMT: pixelformat=0x%08lx, description=%s", fmtdesc.pixelformat, fmtdesc.description);
        CAM_PRINT_FOURCC(fmtdesc.pixelformat);
        int rank = get_rank(fmtdesc.pixelformat);
        if (rank < best_rank) {
            best_rank = rank;
            best_fmt  = fmtdesc.pixelformat;
        }
        fmtdesc.index++;
    }
    if (best_rank < (1 << 29)) {
        setformat.fmt.pix.pixelformat = best_fmt;
        sensor_format_                = best_fmt;
    }

    if (!setformat.fmt.pix.pixelformat) {
        ESP_LOGE(TAG, "no supported pixel format found");
        close(video_fd_);
        video_fd_      = -1;
        sensor_format_ = 0;
        return;
    }

    ESP_LOGI(TAG, "selected pixel format: 0x%08lx", setformat.fmt.pix.pixelformat);

    if (ioctl(video_fd_, VIDIOC_S_FMT, &setformat) != 0) {
        ESP_LOGE(TAG, "VIDIOC_S_FMT failed, errno=%d(%s)", errno, strerror(errno));
        close(video_fd_);
        video_fd_      = -1;
        sensor_format_ = 0;
        return;
    }

#ifdef CONFIG_XIAOZHI_ENABLE_ROTATE_CAMERA_IMAGE
    frame_.width  = setformat.fmt.pix.height;
    frame_.height = setformat.fmt.pix.width;
#else
    frame_.width  = setformat.fmt.pix.width;
    frame_.height = setformat.fmt.pix.height;
#endif

    // 申请缓冲并mmap
    struct v4l2_requestbuffers req = {};
    req.count                      = strcmp(video_device_name, ESP_VIDEO_MIPI_CSI_DEVICE_NAME) == 0 ? 2 : 1;
    req.type                       = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory                     = V4L2_MEMORY_MMAP;
    if (ioctl(video_fd_, VIDIOC_REQBUFS, &req) != 0) {
        ESP_LOGE(TAG, "VIDIOC_REQBUFS failed");
        close(video_fd_);
        video_fd_      = -1;
        sensor_format_ = 0;
        return;
    }
    mmap_buffers_.resize(req.count);
    for (uint32_t i = 0; i < req.count; i++) {
        struct v4l2_buffer buf = {};
        buf.type               = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory             = V4L2_MEMORY_MMAP;
        buf.index              = i;
        if (ioctl(video_fd_, VIDIOC_QUERYBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QUERYBUF failed");
            close(video_fd_);
            video_fd_      = -1;
            sensor_format_ = 0;
            return;
        }
        void* start = mmap(NULL, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, video_fd_, buf.m.offset);
        if (start == MAP_FAILED) {
            ESP_LOGE(TAG, "mmap failed");
            close(video_fd_);
            video_fd_      = -1;
            sensor_format_ = 0;
            return;
        }
        mmap_buffers_[i].start  = start;
        mmap_buffers_[i].length = buf.length;

        if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QBUF failed");
            close(video_fd_);
            video_fd_      = -1;
            sensor_format_ = 0;
            return;
        }
    }

    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(video_fd_, VIDIOC_STREAMON, &type) != 0) {
        ESP_LOGE(TAG, "VIDIOC_STREAMON failed");
        close(video_fd_);
        video_fd_      = -1;
        sensor_format_ = 0;
        return;
    }

#ifdef CONFIG_ESP_VIDEO_ENABLE_ISP_VIDEO_DEVICE
    // 当启用 ISP 时，ISP 需要一些照片来初始化参数，因此开启后后台拍摄5s照片并丢弃
    xTaskCreate(
        [](void* arg) {
            Esp32Camera* self      = static_cast<Esp32Camera*>(arg);
            uint16_t capture_count = 0;
            TickType_t start       = xTaskGetTickCount();
            TickType_t duration    = 5000 / portTICK_PERIOD_MS;  // 5s
            while ((xTaskGetTickCount() - start) < duration) {
                struct v4l2_buffer buf = {};
                buf.type               = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                buf.memory             = V4L2_MEMORY_MMAP;
                if (ioctl(self->video_fd_, VIDIOC_DQBUF, &buf) != 0) {
                    ESP_LOGE(TAG, "VIDIOC_DQBUF failed during init");
                    vTaskDelay(10 / portTICK_PERIOD_MS);
                    continue;
                }
                if (ioctl(self->video_fd_, VIDIOC_QBUF, &buf) != 0) {
                    ESP_LOGE(TAG, "VIDIOC_QBUF failed during init");
                }
                capture_count++;
            }
            ESP_LOGI(TAG, "Camera init success, captured %d frames in %dms", capture_count,
                     (xTaskGetTickCount() - start) * portTICK_PERIOD_MS);
            self->streaming_on_ = true;
            vTaskDelete(NULL);
        },
        "CameraInitTask", 4096, this, 5, nullptr);
#else
    ESP_LOGI(TAG, "Camera init success");
    streaming_on_ = true;
#endif  // CONFIG_ESP_VIDEO_ENABLE_ISP_VIDEO_DEVICE
}

StackChanCamera::~StackChanCamera()
{
    if (streaming_on_ && video_fd_ >= 0) {
        int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        ioctl(video_fd_, VIDIOC_STREAMOFF, &type);
    }
    for (auto& b : mmap_buffers_) {
        if (b.start && b.length) {
            munmap(b.start, b.length);
        }
    }
    if (video_fd_ >= 0) {
        close(video_fd_);
        video_fd_ = -1;
    }
    sensor_format_ = 0;
    esp_video_deinit();
}

void StackChanCamera::SetExplainUrl(const std::string& url, const std::string& token)
{
    explain_url_   = url;
    explain_token_ = token;
}

static v4l2_pix_fmt_t jpeg_encode_format_for(v4l2_pix_fmt_t frame_format)
{
    // Keep the encoder input consistent with the frame FourCC. Do not reinterpret
    // YUV buffers as RGB; image_to_jpeg_cb supports YUYV/YUV422P directly.
    return frame_format;
}

static bool log_base64_camera_raw(const uint8_t* data, size_t len, uint16_t width, uint16_t height,
                                  v4l2_pix_fmt_t format, size_t chunk_size)
{
    if (data == nullptr || len == 0) {
        ESP_LOGE(TAG, "raw dump has no data");
        return false;
    }

    constexpr size_t kMaxRawChunk = 768;
    if (chunk_size == 0 || chunk_size > kMaxRawChunk) {
        chunk_size = kMaxRawChunk;
    }
    chunk_size -= chunk_size % 3;
    if (chunk_size == 0) {
        chunk_size = 3;
    }

    uint8_t encoded[((kMaxRawChunk + 2) / 3) * 4 + 1];
    const size_t chunks = (len + chunk_size - 1) / chunk_size;
    printf("CAMRAW:BEGIN width=%u height=%u format=0x%08lx len=%u chunk=%u chunks=%u\n", width, height,
           (unsigned long)format, (unsigned)len, (unsigned)chunk_size, (unsigned)chunks);

    for (size_t offset = 0, index = 0; offset < len; offset += chunk_size, index++) {
        const size_t raw_len = MIN(chunk_size, len - offset);
        size_t out_len       = 0;
        // dlen must include room for mbedtls' terminating NUL; encoded[] is sized for base64+NUL,
        // so pass the full size. Passing sizeof-1 made a full 768B chunk fail with -138
        // (PSA_ERROR_BUFFER_TOO_SMALL), aborting the dump at index 0.
        int ret = mbedtls_base64_encode(encoded, sizeof(encoded), &out_len, data + offset, raw_len);
        if (ret != 0) {
            ESP_LOGE(TAG, "base64 encode failed: %d", ret);
            printf("CAMRAW:ABORT index=%u err=%d\n", (unsigned)index, ret);
            return false;
        }
        encoded[out_len] = '\0';
        printf("CAMRAW:DATA index=%u offset=%u raw=%u b64=%s\n", (unsigned)index, (unsigned)offset,
               (unsigned)raw_len, encoded);
        if ((index % 16) == 15) {
            fflush(stdout);
            // This runs on the CPU0-pinned `main` task and streams ~200 chunks over serial
            // (~18s). The Task WDT here watches IDLE0, which is lower priority than main, so it
            // only runs when main actually blocks. pdMS_TO_TICKS(1) is 0 ticks at a 100Hz tick,
            // making vTaskDelay a bare yield that never lets IDLE0 run -> WDT fired and its log
            // message spliced into a b64 line, corrupting a chunk. Block at least one full tick
            // so IDLE0 gets scheduled and feeds its watchdog. Also feed our own WDT if subscribed.
            if (esp_task_wdt_status(nullptr) == ESP_OK) {
                esp_task_wdt_reset();
            }
            vTaskDelay(MAX(pdMS_TO_TICKS(10), 1));
        }
    }

    printf("CAMRAW:END len=%u\n", (unsigned)len);
    fflush(stdout);
    return true;
}

struct CameraFrameQuality {
    uint16_t first = 0;
    uint16_t min = 0xFFFF;
    uint16_t max = 0;
    uint32_t varied = 0;
    uint32_t sampled = 0;
    uint32_t green_dominant = 0;
    bool yuv = false;
    // RGB565 lightweight green/corruption detector accumulators (raw 5/6-bit channel sums).
    // Filled branch-free; the verdict (sign of cov(R,G) + green dominance) is applied once later.
    uint32_t n = 0;
    int64_t sum_r = 0, sum_g = 0, sum_b = 0, sum_rg = 0;
};

static uint8_t clamp_u8(int value)
{
    if (value < 0) return 0;
    if (value > 255) return 255;
    return static_cast<uint8_t>(value);
}

static bool yuv_pixel_is_green(uint8_t y, uint8_t u, uint8_t v)
{
    int c = static_cast<int>(y) - 16;
    int d = static_cast<int>(u) - 128;
    int e = static_cast<int>(v) - 128;
    uint8_t r = clamp_u8((298 * c + 409 * e + 128) >> 8);
    uint8_t g = clamp_u8((298 * c - 100 * d - 208 * e + 128) >> 8);
    uint8_t b = clamp_u8((298 * c + 516 * d + 128) >> 8);
    return g > 160 && g > r + 40 && g > b + 40;
}

// Sample a few contiguous rows spread vertically. Reading each row contiguously keeps
// memory access sequential (prefetch-friendly); spreading the rows avoids the blind spot
// where a partially-updated frame is intact at the top but corrupt below (observed on this
// sensor). The loop is branch-free — it only accumulates channel sums and the R*G cross
// term. All thresholds are applied once, later, in looks_like_bad_green_frame().
static CameraFrameQuality analyze_rgb565_frame(const uint8_t* data, size_t len, uint32_t width,
                                               bool swap_bytes = false)
{
    CameraFrameQuality q;
    if (data == nullptr || len < 2 || width == 0) {
        return q;
    }
    // The verdict is computed on little-endian RGB565 samples. When the source is the raw mmap
    // buffer for a format whose copy path byte-swaps to LE (YUV422P/RGB565X, or RGB565 under
    // CONFIG_XIAOZHI_ENABLE_CAMERA_ENDIANNESS_SWAP), swap_bytes==true so we interpret each 16-bit
    // pixel as big-endian here — yielding the exact same channel values as reading post-copy
    // frame_.data. Otherwise read low byte first (already LE).
    q.first = swap_bytes ? (uint16_t)((data[0] << 8) | data[1]) : (uint16_t)(data[0] | (data[1] << 8));

    const uint32_t pixels = (uint32_t)(len / 2);
    const uint32_t height = pixels / width;
    if (height == 0) {
        return q;
    }
    constexpr uint32_t kStrips = 5;
    for (uint32_t s = 1; s <= kStrips; s++) {
        uint32_t y = (uint32_t)((uint64_t)s * height / (kStrips + 1));
        if (y >= height) y = height - 1;
        const uint8_t* row = data + (size_t)y * width * 2;
        for (uint32_t x = 0; x < width; x++) {
            uint16_t v = swap_bytes ? (uint16_t)((row[2 * x] << 8) | row[2 * x + 1])
                                    : (uint16_t)(row[2 * x] | (row[2 * x + 1] << 8));
            uint32_t r = (v >> 11) & 0x1f;
            uint32_t g = (v >> 5) & 0x3f;
            uint32_t b = v & 0x1f;
            q.sum_r += r;
            q.sum_g += g;
            q.sum_b += b;
            q.sum_rg += (int64_t)r * (int64_t)g;
            q.n++;
        }
    }
    return q;
}

static CameraFrameQuality analyze_yuyv_frame(const uint8_t* data, size_t len)
{
    CameraFrameQuality q;
    q.yuv = true;
    if (data == nullptr || len < 4) {
        return q;
    }

    const size_t macropixel_count = len / 4;
    q.first = static_cast<uint16_t>((data[0] << 8) | data[1]);
    for (size_t i = 0; i < macropixel_count; i += 4) {
        const uint8_t* p = data + i * 4;
        uint16_t signature = static_cast<uint16_t>((p[1] << 8) | p[3]);  // U/V fingerprint
        if (signature < q.min) q.min = signature;
        if (signature > q.max) q.max = signature;
        if (signature != static_cast<uint16_t>((data[1] << 8) | data[3])) q.varied++;
        if (yuv_pixel_is_green(p[0], p[1], p[3])) q.green_dominant++;
        if (yuv_pixel_is_green(p[2], p[1], p[3])) q.green_dominant++;
        q.sampled += 2;
    }
    return q;
}

static CameraFrameQuality analyze_frame_by_format(const uint8_t* data, size_t len, v4l2_pix_fmt_t format,
                                                  uint32_t width, bool swap_bytes = false)
{
    if (format == V4L2_PIX_FMT_YUYV) {
        return analyze_yuyv_frame(data, len);
    }
    return analyze_rgb565_frame(data, len, width, swap_bytes);
}

static bool looks_like_bad_green_frame(const CameraFrameQuality& q)
{
    if (q.yuv) {
        if (q.sampled == 0) {
            return true;
        }
        return q.green_dominant > (q.sampled * 90 / 100);
    }

    // RGB565 corruption (the transient "green frame" on this sensor) decorrelates the green
    // channel from luminance while R and B still track the scene. Detect it by the SIGN of
    // cov(R,G): scale-invariant, so no divide / sqrt / variance is needed.
    //   cov(R,G) ∝ C = n*Σ(r*g) − Σr*Σg ;  a normal frame gives C>0, a green-corrupt one C<0.
    // A near-uniform all-green buffer can still read slightly positive, so also flag extreme
    // green dominance: Σg*2 > 3*(Σr+Σb) ≈ G/avg(R,B) > 1.5 in raw 5/6-bit units (G is 6-bit,
    // R/B are 5-bit, so the 2:3 factors normalize the bit depths). A false positive only costs
    // one bounded retry; passing a corrupt frame downstream is worse.
    if (q.n == 0) {
        return true;
    }
    int64_t cov = (int64_t)q.n * q.sum_rg - q.sum_r * q.sum_g;
    bool green_decorrelated = cov < 0;
    bool extreme_green = (q.sum_g * 2) > (3 * (q.sum_r + q.sum_b));
    return green_decorrelated || extreme_green;
}

static void copy_frame_data_by_format(v4l2_pix_fmt_t format, uint8_t* dst, const void* src, size_t len)
{
#ifdef CONFIG_XIAOZHI_ENABLE_CAMERA_ENDIANNESS_SWAP
    if (format == V4L2_PIX_FMT_RGB565) {
        auto src16 = static_cast<const uint16_t*>(src);
        auto dst16 = reinterpret_cast<uint16_t*>(dst);
        size_t count = len / 2;
        for (size_t i = 0; i < count; i++) {
            dst16[i] = __builtin_bswap16(src16[i]);
        }
        return;
    }
#endif
    memcpy(dst, src, len);
}

bool StackChanCamera::EncodeToJpegDataUri(std::string& data_uri, int quality)
{
    data_uri.clear();
    if (encoder_thread_.joinable()) {
        encoder_thread_.join();
    }
    if (frame_.data == nullptr || frame_.len == 0) {
        ESP_LOGE(TAG, "No captured frame available for JPEG encoding");
        return false;
    }

    std::string jpeg_data;
#ifdef CONFIG_XIAOZHI_CAMERA_ALLOW_JPEG_INPUT
    if (frame_.format == V4L2_PIX_FMT_JPEG) {
        jpeg_data.assign(reinterpret_cast<const char*>(frame_.data), frame_.len);
    } else
#endif
    {
        const uint16_t w = frame_.width ? frame_.width : 320;
        const uint16_t h = frame_.height ? frame_.height : 240;
        const v4l2_pix_fmt_t enc_fmt = jpeg_encode_format_for(frame_.format);
        bool ok = image_to_jpeg_cb(
            frame_.data, frame_.len, w, h, enc_fmt, quality,
            [](void* arg, size_t index, const void* data, size_t len) -> size_t {
                auto output = static_cast<std::string*>(arg);
                if (data != nullptr && len > 0) {
                    output->append(static_cast<const char*>(data), len);
                }
                return len;
            },
            &jpeg_data);
        if (!ok || jpeg_data.empty()) {
            ESP_LOGE(TAG, "Failed to encode captured frame to JPEG");
            return false;
        }
    }

    size_t encoded_len = 0;
    mbedtls_base64_encode(nullptr, 0, &encoded_len, reinterpret_cast<const unsigned char*>(jpeg_data.data()),
                          jpeg_data.size());
    std::string encoded(encoded_len, '\0');
    size_t actual_len = 0;
    if (mbedtls_base64_encode(reinterpret_cast<unsigned char*>(encoded.data()), encoded.size(), &actual_len,
                              reinterpret_cast<const unsigned char*>(jpeg_data.data()), jpeg_data.size()) != 0) {
        ESP_LOGE(TAG, "Failed to base64 encode JPEG data");
        return false;
    }
    encoded.resize(actual_len);
    data_uri = "data:image/jpeg;base64,";
    data_uri += encoded;
    ESP_LOGI(TAG, "Encoded camera attachment: jpeg=%u bytes, data_uri=%u bytes", (unsigned)jpeg_data.size(),
             (unsigned)data_uri.size());
    return true;
}

bool StackChanCamera::Capture()
{
    // Original photo/vision behavior, untouched in spirit: shutter sound + grab + on-screen
    // color preview.
    hal_bridge::app_play_sound(OGG_CAMERA_SHUTTER);
    if (!captureFrame(/*warmup_frames=*/2)) {
        return false;
    }
    return renderPreview();
}

bool StackChanCamera::Capture(const FrameHandler& forward)
{
    // Grab a frame and hand it to the caller (no shutter, no built-in preview). warmup_frames=0:
    // continuous capture wants the freshest frame with minimal latency (the green-frame validator
    // still guards quality). On the RGB565-family fast path, `forward` fires INSIDE captureFrame on
    // the raw mmap buffer (no ~150KB alloc/copy), with the buffer QBUF'd immediately afterward; on
    // the non-RGB565-family fallback, captureFrame copies into frame_.data and invokes `forward` on
    // it (swap_bytes=false). Either way the handler is driven from captureFrame, so nothing here
    // touches frame_. Returns false if capture failed.
    return captureFrame(/*warmup_frames=*/0, &forward);
}

bool StackChanCamera::captureFrame(int warmup_frames, const FrameHandler* raw_forward)
{
    const int64_t t_total0 = esp_timer_get_time();
    int64_t join_us        = 0;
    if (encoder_thread_.joinable()) {
        const int64_t t_join0 = esp_timer_get_time();
        encoder_thread_.join();
        join_us = esp_timer_get_time() - t_join0;
    }

    if (!streaming_on_ || video_fd_ < 0) {
        return false;
    }

    bool captured_frame = false;
    // Photos pass warmup_frames=2 to discard stale/under-exposed buffered frames after a
    // head move. Continuous tracking passes 0: the sensor is already streaming so the next
    // frame is fresh, and the green-frame validator below still rejects bad frames. Skipping
    // the 2 warmup grabs (~60-90 ms at 30 fps) is the single biggest preview-FPS win.
    const int kWarmupFrames = warmup_frames;
    // This GC0308 module intermittently emits corrupt/green frames; the validator discards them
    // and retries. Each retry costs ~80-130ms (one frame + a 30ms settle), so 12 validated
    // attempts (~1-1.5s worst case) stays well under the photo/vision timeouts while making a
    // run of consecutive bad frames very unlikely to fail the capture.
    const int kMaxCaptureAttempts = kWarmupFrames + 12;
    for (int i = 0; i < kMaxCaptureAttempts; i++) {
        struct v4l2_buffer buf = {};
        buf.type               = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory             = V4L2_MEMORY_MMAP;
        const int64_t t_dq0 = esp_timer_get_time();
        if (ioctl(video_fd_, VIDIOC_DQBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_DQBUF failed");
            return false;
        }
        const int64_t t_dq1 = esp_timer_get_time();
        int64_t alloc_us    = 0;
        int64_t copy_us     = 0;
        int64_t diag_us     = 0;
        int64_t rotate_us   = 0;
        if (i >= kWarmupFrames) {
            // Validate the RAW mmap buffer BEFORE alloc/copy so a bad green/uniform frame costs
            // only a QBUF + retry — no ~150KB PSRAM alloc and no byteswap copy. To keep the
            // verdict bit-identical to analyzing post-copy frame_.data, reading the raw buffer
            // must apply the same per-pixel byteswap the copy step would: YUV422P and RGB565X are
            // always swapped (BE->LE), and RGB565 is swapped only when the endianness-swap config
            // is enabled. YUYV is byte-order-agnostic in its analyzer, so the flag is ignored
            // there. The analyzer maps YUV422P/RGB565X onto the rgb565 path (only YUYV is special).
            bool raw_bswap = (sensor_format_ == V4L2_PIX_FMT_YUV422P) || (sensor_format_ == V4L2_PIX_FMT_RGB565X);
#ifdef CONFIG_XIAOZHI_ENABLE_CAMERA_ENDIANNESS_SWAP
            if (sensor_format_ == V4L2_PIX_FMT_RGB565) raw_bswap = true;
#endif
            const int64_t t_diag0 = esp_timer_get_time();
            auto diag = analyze_frame_by_format((const uint8_t*)mmap_buffers_[buf.index].start, buf.bytesused,
                                                sensor_format_, frame_.width, raw_bswap);
            int64_t diag_cov = diag.n ? ((int64_t)diag.n * diag.sum_rg - diag.sum_r * diag.sum_g) : 0;
            ESP_LOGI(TAG,
                     "[DIAG] frame %dx%d fmt=0x%08lx len=%u first=0x%04x n=%lu sumR=%lld sumG=%lld sumB=%lld "
                     "cov=%lld free_psram=%u free_int=%u",
                     (int)frame_.width, (int)frame_.height, (unsigned long)sensor_format_, (unsigned)buf.bytesused,
                     diag.first, (unsigned long)diag.n, (long long)diag.sum_r, (long long)diag.sum_g,
                     (long long)diag.sum_b, (long long)diag_cov,
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
            diag_us = esp_timer_get_time() - t_diag0;
            if (looks_like_bad_green_frame(diag)) {
                bool can_retry = i + 1 < kMaxCaptureAttempts;
                ESP_LOGW(TAG, "discard suspicious green/uniform camera frame%s %d/%d",
                         can_retry ? ", retry" : "", i - kWarmupFrames + 1,
                         kMaxCaptureAttempts - kWarmupFrames);
                if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                    ESP_LOGE(TAG, "Retry cleanup: VIDIOC_QBUF failed");
                }
                if (can_retry) {
                    vTaskDelay(pdMS_TO_TICKS(30));
                }
                continue;
            }

            // Tracking fast path: when a raw-forward handler is supplied AND the sensor streams an
            // RGB565-family format (this board's GC0308 always does), hand the caller the validated
            // raw mmap buffer DIRECTLY — no ~150KB PSRAM alloc, no byteswap copy, no rotate. The
            // caller samples it cheaply while it is still dequeued; raw_bswap (computed above for
            // the green check) tells it whether to byteswap each sampled BE pixel, exactly matching
            // what the copy path would have produced. QBUF immediately after so the single DVP mmap
            // buffer (req.count==1) is not held across the caller's later inference. frame_ is left
            // untouched (the photo path's last buffer is preserved / simply unused here).
            const bool rgb565_family = (sensor_format_ == V4L2_PIX_FMT_RGB565) ||
                                       (sensor_format_ == V4L2_PIX_FMT_RGB565X) ||
                                       (sensor_format_ == V4L2_PIX_FMT_YUV422P);
            if (raw_forward && *raw_forward && rgb565_family) {
                (*raw_forward)((const uint8_t*)mmap_buffers_[buf.index].start, frame_.width, frame_.height,
                               (int)sensor_format_, raw_bswap);
                const int64_t t_q0_fast = esp_timer_get_time();
                if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                    ESP_LOGE(TAG, "VIDIOC_QBUF failed");
                }
                ESP_LOGI(TAG,
                         "[PERF] camera_capture(raw) warmup=%d attempt=%d join=%.2f dq=%.2f diag=%.2f q=%.2f "
                         "total=%.2f frame=%ux%u fmt=0x%08lx swap=%d",
                         warmup_frames, i, join_us / 1000.0f, (t_dq1 - t_dq0) / 1000.0f, diag_us / 1000.0f,
                         (esp_timer_get_time() - t_q0_fast) / 1000.0f,
                         (esp_timer_get_time() - t_total0) / 1000.0f, (unsigned)frame_.width,
                         (unsigned)frame_.height, (unsigned long)sensor_format_, (int)raw_bswap);
                captured_frame = true;
                break;
            }

            // 保存帧副本到PSRAM
            const int64_t t_alloc0 = esp_timer_get_time();
            if (frame_.data) {
                heap_caps_free(frame_.data);
                frame_.data   = nullptr;
                frame_.format = 0;
            }
            frame_.len  = buf.bytesused;
            frame_.data = (uint8_t*)heap_caps_malloc(frame_.len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!frame_.data) {
                ESP_LOGE(TAG, "alloc frame copy failed: need allocate %lu bytes", buf.bytesused);
                if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                    ESP_LOGE(TAG, "Cleanup: VIDIOC_QBUF failed");
                }
                return false;
            }
            alloc_us = esp_timer_get_time() - t_alloc0;

#ifdef CONFIG_XIAOZHI_ENABLE_ROTATE_CAMERA_IMAGE
            ESP_LOGD(TAG, "mmap_buffers_[buf.index].length = %d, sensor_width = %d, sensor_height = %d",
                     mmap_buffers_[buf.index].length, sensor_width_, sensor_height_);
#else
            ESP_LOGD(TAG, "mmap_buffers_[buf.index].length = %d, frame.width = %d, frame.height = %d",
                     mmap_buffers_[buf.index].length, frame_.width, frame_.height);
#endif  // CONFIG_XIAOZHI_ENABLE_ROTATE_CAMERA_IMAGE
            ESP_LOG_BUFFER_HEXDUMP(TAG, mmap_buffers_[buf.index].start, MIN(mmap_buffers_[buf.index].length, 64),
                                   ESP_LOG_DEBUG);

            const int64_t t_copy0 = esp_timer_get_time();
            switch (sensor_format_) {
                case V4L2_PIX_FMT_RGB565:
                case V4L2_PIX_FMT_RGB24:
                case V4L2_PIX_FMT_YUYV:
                case V4L2_PIX_FMT_YUV420:
                case V4L2_PIX_FMT_GREY:
#ifdef CONFIG_XIAOZHI_CAMERA_ALLOW_JPEG_INPUT
                case V4L2_PIX_FMT_JPEG:
#endif  // CONFIG_XIAOZHI_CAMERA_ALLOW_JPEG_INPUT
                    copy_frame_data_by_format(sensor_format_, frame_.data, mmap_buffers_[buf.index].start,
                                              MIN(mmap_buffers_[buf.index].length, frame_.len));
                    frame_.format = sensor_format_;
                    break;
                case V4L2_PIX_FMT_YUV422P: {
                    // This GC0308 module reports YUV422P but actually streams big-endian RGB565:
                    // the raw buffer only decodes correctly as RGB565-BE, and the sensor's nominal
                    // "RGB565" mode (reg 0x24=0xa6) produces corrupt frames while this "YUV422" mode
                    // (0xa2) yields clean RGB565. Treat it exactly like RGB565X — byte-swap BE->LE so
                    // the RGB565_LE downstream paths (preview/rotate/JPEG) get correct colors.
                    auto src16         = (uint16_t*)mmap_buffers_[buf.index].start;
                    auto dst16         = (uint16_t*)frame_.data;
                    size_t pixel_count = (size_t)frame_.width * (size_t)frame_.height;
                    for (size_t i = 0; i < pixel_count; i++) {
                        dst16[i] = __builtin_bswap16(src16[i]);
                    }
                    frame_.format = V4L2_PIX_FMT_RGB565;
                    break;
                }
                case V4L2_PIX_FMT_RGB565X: {
                    // 大端序的 RGB565 需要转换为小端序
                    // 目前 esp_video 的大小端都会返回格式为 RGB565，不会返回格式为 RGB565X，此 case 用于未来版本兼容
                    auto src16         = (uint16_t*)mmap_buffers_[buf.index].start;
                    auto dst16         = (uint16_t*)frame_.data;
                    size_t pixel_count = (size_t)frame_.width * (size_t)frame_.height;
                    for (size_t i = 0; i < pixel_count; i++) {
                        dst16[i] = __builtin_bswap16(src16[i]);
                    }
                    frame_.format = V4L2_PIX_FMT_RGB565;
                    break;
                }
                default:
                    ESP_LOGE(TAG, "unsupported sensor format: 0x%08lx", sensor_format_);
                    if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                        ESP_LOGE(TAG, "Cleanup: VIDIOC_QBUF failed");
                    }
                    return false;
            }
            copy_us = esp_timer_get_time() - t_copy0;

#ifdef CONFIG_XIAOZHI_ENABLE_ROTATE_CAMERA_IMAGE
            const int64_t t_rotate0 = esp_timer_get_time();
#ifndef CONFIG_SOC_PPA_SUPPORTED
            uint8_t* rotate_dst =
                (uint8_t*)heap_caps_aligned_alloc(64, frame_.len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (rotate_dst == nullptr) {
                ESP_LOGE(TAG, "Failed to allocate memory for rotate image");
                if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                    ESP_LOGE(TAG, "Cleanup: VIDIOC_QBUF failed");
                }
                return false;
            }
            uint8_t* rotate_src = (uint8_t*)frame_.data;

            esp_imgfx_rotate_cfg_t rotate_cfg = {
                .in_res =
                    {
                        .width  = static_cast<int16_t>(sensor_width_),
                        .height = static_cast<int16_t>(sensor_height_),
                    },
                .degree = IMAGE_ROTATION_ANGLE,
            };
            switch (frame_.format) {
                case V4L2_PIX_FMT_RGB565:
                    rotate_cfg.in_pixel_fmt = ESP_IMGFX_PIXEL_FMT_RGB565_LE;
                    break;
                case V4L2_PIX_FMT_YUYV:
                    rotate_cfg.in_pixel_fmt = ESP_IMGFX_PIXEL_FMT_YUYV;
                    break;
                case V4L2_PIX_FMT_GREY:
                    rotate_cfg.in_pixel_fmt = ESP_IMGFX_PIXEL_FMT_Y;
                    break;
                case V4L2_PIX_FMT_RGB24:
                    rotate_cfg.in_pixel_fmt = ESP_IMGFX_PIXEL_FMT_RGB888;
                    break;
                default:
                    ESP_LOGE(TAG, "unsupported sensor format: 0x%08lx", sensor_format_);
                    if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                        ESP_LOGE(TAG, "Cleanup: VIDIOC_QBUF failed");
                    }
                    return false;
            }
            esp_imgfx_rotate_handle_t rotate_handle = nullptr;
            esp_imgfx_err_t imgfx_err               = esp_imgfx_rotate_open(&rotate_cfg, &rotate_handle);
            if (imgfx_err != ESP_IMGFX_ERR_OK || rotate_handle == nullptr) {
                ESP_LOGE(TAG, "esp_imgfx_rotate_create failed");
                if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                    ESP_LOGE(TAG, "Cleanup: VIDIOC_QBUF failed");
                }
                return false;
            }

            esp_imgfx_data_t rotate_input_data = {
                .data     = rotate_src,
                .data_len = frame_.len,
            };
            esp_imgfx_data_t rotate_output_data = {
                .data     = rotate_dst,
                .data_len = frame_.len,
            };

            imgfx_err = esp_imgfx_rotate_process(rotate_handle, &rotate_input_data, &rotate_output_data);
            if (imgfx_err != ESP_IMGFX_ERR_OK) {
                ESP_LOGE(TAG, "esp_imgfx_rotate_process failed");
                heap_caps_free(rotate_dst);
                rotate_dst = nullptr;
                if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                    ESP_LOGE(TAG, "Cleanup: VIDIOC_QBUF failed");
                }
                esp_imgfx_rotate_close(rotate_handle);
                rotate_handle = nullptr;
                return false;
            }

            frame_.data = rotate_dst;

            heap_caps_free(rotate_src);
            rotate_src = nullptr;

            esp_imgfx_rotate_close(rotate_handle);
            rotate_handle = nullptr;
#else   // CONFIG_SOC_PPA_SUPPORTED
            uint8_t* rotate_src = nullptr;

            ppa_srm_color_mode_t ppa_color_mode;
            switch (frame_.format) {
                case V4L2_PIX_FMT_RGB565:
                    rotate_src     = (uint8_t*)frame_.data;
                    ppa_color_mode = PPA_SRM_COLOR_MODE_RGB565;
                    break;
                case V4L2_PIX_FMT_RGB24:
                    rotate_src     = (uint8_t*)frame_.data;
                    ppa_color_mode = PPA_SRM_COLOR_MODE_RGB888;
                    break;
                case V4L2_PIX_FMT_YUYV: {
                    ESP_LOGW(TAG, "YUYV format is not supported for PPA rotation, using software conversion to RGB888");
                    rotate_src = (uint8_t*)heap_caps_malloc(frame_.width * frame_.height * 3,
                                                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                    if (rotate_src == nullptr) {
                        ESP_LOGE(TAG, "Failed to allocate memory for rotate image");
                        if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                            ESP_LOGE(TAG, "Cleanup: VIDIOC_QBUF failed");
                        }
                        return false;
                    }
                    esp_imgfx_color_convert_cfg_t convert_cfg = {
                        .in_res        = {.width  = static_cast<int16_t>(frame_.width),
                                          .height = static_cast<int16_t>(frame_.height)},
                        .in_pixel_fmt  = ESP_IMGFX_PIXEL_FMT_YUYV,
                        .out_pixel_fmt = ESP_IMGFX_PIXEL_FMT_RGB888,
                    };
                    esp_imgfx_color_convert_handle_t convert_handle = nullptr;
                    esp_imgfx_err_t err = esp_imgfx_color_convert_open(&convert_cfg, &convert_handle);
                    if (err != ESP_IMGFX_ERR_OK || convert_handle == nullptr) {
                        ESP_LOGE(TAG, "esp_imgfx_color_convert_open failed");
                        heap_caps_free(rotate_src);
                        rotate_src = nullptr;
                        if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                            ESP_LOGE(TAG, "Cleanup: VIDIOC_QBUF failed");
                        }
                        return false;
                    }
                    esp_imgfx_data_t convert_input_data = {
                        .data     = frame_.data,
                        .data_len = frame_.len,
                    };
                    esp_imgfx_data_t convert_output_data = {
                        .data     = rotate_src,
                        .data_len = static_cast<uint32_t>(frame_.width * frame_.height * 3),
                    };
                    err = esp_imgfx_color_convert_process(convert_handle, &convert_input_data, &convert_output_data);
                    if (err != ESP_IMGFX_ERR_OK) {
                        ESP_LOGE(TAG, "esp_imgfx_color_convert_process failed");
                        heap_caps_free(rotate_src);
                        rotate_src = nullptr;
                        esp_imgfx_color_convert_close(convert_handle);
                        convert_handle = nullptr;
                        if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                            ESP_LOGE(TAG, "Cleanup: VIDIOC_QBUF failed");
                        }
                        return false;
                    }
                    esp_imgfx_color_convert_close(convert_handle);
                    convert_handle = nullptr;
                    ppa_color_mode = PPA_SRM_COLOR_MODE_RGB888;
                    heap_caps_free(frame_.data);
                    frame_.data = rotate_src;
                    frame_.len  = frame_.width * frame_.height * 3;
                    break;
                }
                default:
                    ESP_LOGE(TAG, "unsupported sensor format for PPA rotation: 0x%08lx", sensor_format_);
                    if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                        ESP_LOGE(TAG, "Cleanup: VIDIOC_QBUF failed");
                    }
                    return false;
            }

            uint8_t* rotate_dst = (uint8_t*)heap_caps_malloc(
                frame_.width * frame_.height * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT | MALLOC_CAP_CACHE_ALIGNED);
            if (rotate_dst == nullptr) {
                ESP_LOGE(TAG, "Failed to allocate memory for rotate image");
                if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                    ESP_LOGE(TAG, "Cleanup: VIDIOC_QBUF failed");
                }
                return false;
            }

            ppa_client_handle_t ppa_client = nullptr;
            ppa_client_config_t client_cfg = {
                .oper_type             = PPA_OPERATION_SRM,
                .max_pending_trans_num = 1,
            };
            esp_err_t err = ppa_register_client(&client_cfg, &ppa_client);
            if (err != ESP_OK || ppa_client == nullptr) {
                ESP_LOGE(TAG, "ppa_register_client failed: %d", (int)err);
                heap_caps_free(rotate_dst);
                rotate_dst = nullptr;
                if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                    ESP_LOGE(TAG, "Cleanup: VIDIOC_QBUF failed");
                }
                return false;
            }

            ppa_srm_rotation_angle_t ppa_angle = IMAGE_ROTATION_ANGLE;

            ppa_srm_oper_config_t srm_cfg = {};
            srm_cfg.in.buffer             = (void*)rotate_src;
            srm_cfg.in.pic_w              = sensor_width_;
            srm_cfg.in.pic_h              = sensor_height_;
            srm_cfg.in.block_w            = sensor_width_;
            srm_cfg.in.block_h            = sensor_height_;
            srm_cfg.in.block_offset_x     = 0;
            srm_cfg.in.block_offset_y     = 0;
            srm_cfg.in.srm_cm             = ppa_color_mode;

            srm_cfg.out.buffer         = (void*)rotate_dst;
            srm_cfg.out.buffer_size    = frame_.len;
            srm_cfg.out.pic_w          = frame_.width;
            srm_cfg.out.pic_h          = frame_.height;
            srm_cfg.out.block_offset_x = 0;
            srm_cfg.out.block_offset_y = 0;
            srm_cfg.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;

            // 等比例缩放 1.0
            srm_cfg.scale_x        = 1.0f;
            srm_cfg.scale_y        = 1.0f;
            srm_cfg.rotation_angle = ppa_angle;
            srm_cfg.mode           = PPA_TRANS_MODE_BLOCKING;
            srm_cfg.user_data      = nullptr;

            err = ppa_do_scale_rotate_mirror(ppa_client, &srm_cfg);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "ppa_do_scale_rotate_mirror failed: %d", (int)err);
                heap_caps_free(rotate_dst);
                rotate_dst = nullptr;
                (void)ppa_unregister_client(ppa_client);
                if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                    ESP_LOGE(TAG, "Cleanup: VIDIOC_QBUF failed");
                }
                return false;
            }

            (void)ppa_unregister_client(ppa_client);

            frame_.data   = rotate_dst;
            frame_.len    = frame_.width * frame_.height * 2;
            frame_.format = V4L2_PIX_FMT_RGB565;
            heap_caps_free(rotate_src);
            rotate_src = nullptr;
#endif  // CONFIG_SOC_PPA_SUPPORTED
            rotate_us = esp_timer_get_time() - t_rotate0;
#endif  // CONFIG_XIAOZHI_ENABLE_ROTATE_CAMERA_IMAGE
            captured_frame = true;
        }

        const int64_t t_q0 = esp_timer_get_time();
        if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QBUF failed");
        }
        const int64_t t_q1 = esp_timer_get_time();
        if (captured_frame) {
            ESP_LOGI(TAG,
                     "[PERF] camera_capture warmup=%d attempt=%d join=%.2f dq=%.2f alloc=%.2f copy=%.2f diag=%.2f "
                     "rotate=%.2f q=%.2f total=%.2f frame=%ux%u len=%u fmt=0x%08lx",
                     warmup_frames,
                     i,
                     join_us / 1000.0f,
                     (t_dq1 - t_dq0) / 1000.0f,
                     alloc_us / 1000.0f,
                     copy_us / 1000.0f,
                     diag_us / 1000.0f,
                     rotate_us / 1000.0f,
                     (t_q1 - t_q0) / 1000.0f,
                     (t_q1 - t_total0) / 1000.0f,
                     (unsigned)frame_.width,
                     (unsigned)frame_.height,
                     (unsigned)frame_.len,
                     (unsigned long)frame_.format);
            // Non-RGB565-family fallback: the RGB565-family fast path already broke out before the
            // copy, so reaching here with raw_forward set means we took the full-copy path for a
            // format that can't be sampled raw. Drive the caller's handler on the copied (LE)
            // frame_.data — buffer already QBUF'd — with swap_bytes=false to match the old code.
            if (raw_forward && *raw_forward) {
                (*raw_forward)(frame_.data, frame_.width, frame_.height, (int)frame_.format, /*swap_bytes=*/false);
            }
            break;
        }
    }

    if (!captured_frame) {
        ESP_LOGE(TAG, "failed to capture a valid camera frame after retries");
        return false;
    }

    return true;
}

bool StackChanCamera::renderPreview()
{
    // 显示预览图片
    auto display = dynamic_cast<LvglDisplay*>(Board::GetInstance().GetDisplay());
    if (display != nullptr) {
        if (!frame_.data) {
            ESP_LOGE(TAG, "frame.data is null");
            return false;
        }
        uint16_t w                     = frame_.width;
        uint16_t h                     = frame_.height;
        size_t lvgl_image_size         = frame_.len;
        size_t stride                  = ((w * 2) + 3) & ~3;  // 4字节对齐
        lv_color_format_t color_format = LV_COLOR_FORMAT_RGB565;
        uint8_t* data                  = nullptr;

        ESP_LOGD(TAG, "preview build: frame.format=0x%08lx sensor_format=0x%08lx w=%u h=%u len=%u",
                 (unsigned long)frame_.format, (unsigned long)sensor_format_, (unsigned)w, (unsigned)h,
                 (unsigned)frame_.len);

        switch (frame_.format) {
            // LVGL 显示 YUV 系的图像似乎都有问题，暂时转换为 RGB565 显示
            case V4L2_PIX_FMT_YUYV: {
                color_format = LV_COLOR_FORMAT_RGB565;
                data = (uint8_t*)heap_caps_malloc((size_t)w * h * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if (data == nullptr) {
                    ESP_LOGE(TAG, "Failed to allocate memory for preview image");
                    return false;
                }
                esp_imgfx_color_convert_cfg_t convert_cfg = {
                    .in_res = {.width = static_cast<int16_t>(frame_.width),
                               .height = static_cast<int16_t>(frame_.height)},
                    .in_pixel_fmt = ESP_IMGFX_PIXEL_FMT_YUYV,
                    .out_pixel_fmt = ESP_IMGFX_PIXEL_FMT_RGB565_LE,
                    .color_space_std = ESP_IMGFX_COLOR_SPACE_STD_BT601,
                };
                esp_imgfx_color_convert_handle_t convert_handle = nullptr;
                esp_imgfx_err_t err = esp_imgfx_color_convert_open(&convert_cfg, &convert_handle);
                if (err != ESP_IMGFX_ERR_OK || convert_handle == nullptr) {
                    ESP_LOGE(TAG, "esp_imgfx_color_convert_open failed");
                    heap_caps_free(data);
                    data = nullptr;
                    return false;
                }
                esp_imgfx_data_t convert_input_data = {
                    .data = frame_.data,
                    .data_len = frame_.len,
                };
                esp_imgfx_data_t convert_output_data = {
                    .data = data,
                    .data_len = static_cast<uint32_t>((size_t)w * h * 2),
                };
                err = esp_imgfx_color_convert_process(convert_handle, &convert_input_data, &convert_output_data);
                if (err != ESP_IMGFX_ERR_OK) {
                    ESP_LOGE(TAG, "esp_imgfx_color_convert_process failed");
                    heap_caps_free(data);
                    data = nullptr;
                    esp_imgfx_color_convert_close(convert_handle);
                    convert_handle = nullptr;
                    return false;
                }
                esp_imgfx_color_convert_close(convert_handle);
                convert_handle = nullptr;
                lvgl_image_size = (size_t)w * h * 2;
                break;
            }

            case V4L2_PIX_FMT_RGB565: {
                data = (uint8_t*)heap_caps_malloc(w * h * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if (data == nullptr) {
                    ESP_LOGE(TAG, "Failed to allocate memory for preview image");
                    return false;
                }
                memcpy(data, frame_.data, MIN(frame_.len, (size_t)w * h * 2));
                lvgl_image_size = (size_t)w * h * 2;
                break;
            }

#ifdef CONFIG_XIAOZHI_CAMERA_ALLOW_JPEG_INPUT
            case V4L2_PIX_FMT_JPEG: {
                uint8_t* out_data = nullptr;  // out data is allocated by jpeg_to_image
                size_t out_len    = 0;
                size_t out_width  = 0;
                size_t out_height = 0;
                size_t out_stride = 0;

                esp_err_t ret =
                    jpeg_to_image(frame_.data, frame_.len, &out_data, &out_len, &out_width, &out_height, &out_stride);
                if (ret != ESP_OK) {
                    ESP_LOGE(TAG, "Failed to decode JPEG image: %d (%s)", (int)ret, esp_err_to_name(ret));
                    if (out_data) {
                        heap_caps_free(out_data);
                        out_data = nullptr;
                    }
                    return false;
                }

                data            = out_data;
                w               = out_width;
                h               = out_height;
                lvgl_image_size = out_len;
                stride          = out_stride;
                break;
            }
#endif
            default:
                ESP_LOGE(TAG, "unsupported frame format: 0x%08lx", frame_.format);
                return false;
        }

        auto image = std::make_unique<LvglAllocatedImage>(data, lvgl_image_size, w, h, stride, color_format);
        display->SetPreviewImage(std::move(image));
    }
    return true;
}

bool StackChanCamera::DumpRawCaptureToLog()
{
    if (encoder_thread_.joinable()) {
        encoder_thread_.join();
    }

    if (!streaming_on_ || video_fd_ < 0) {
        ESP_LOGE(TAG, "camera stream is not ready for raw dump");
        return false;
    }

    constexpr int kWarmupFrames = 2;
    for (int i = 0; i <= kWarmupFrames; i++) {
        struct v4l2_buffer buf = {};
        buf.type               = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory             = V4L2_MEMORY_MMAP;
        if (ioctl(video_fd_, VIDIOC_DQBUF, &buf) != 0) {
            ESP_LOGE(TAG, "raw dump VIDIOC_DQBUF failed");
            return false;
        }

        bool ok = true;
        if (i == kWarmupFrames) {
            const size_t len = MIN((size_t)buf.bytesused, mmap_buffers_[buf.index].length);
            ok = log_base64_camera_raw(static_cast<const uint8_t*>(mmap_buffers_[buf.index].start), len, frame_.width,
                                       frame_.height, sensor_format_, 768);
        }

        if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
            ESP_LOGE(TAG, "raw dump VIDIOC_QBUF failed");
            return false;
        }
        if (!ok) {
            return false;
        }
    }

    return true;
}

bool StackChanCamera::PumpOneFrame()
{
    if (!streaming_on_ || video_fd_ < 0) {
        return false;
    }

    struct v4l2_buffer buf = {};
    buf.type               = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory             = V4L2_MEMORY_MMAP;
    const int64_t t0       = esp_timer_get_time();
    if (ioctl(video_fd_, VIDIOC_DQBUF, &buf) != 0) {
        ESP_LOGE(TAG, "keepalive VIDIOC_DQBUF failed");
        return false;
    }
    const int64_t t_dq = esp_timer_get_time();
    if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
        ESP_LOGE(TAG, "keepalive VIDIOC_QBUF failed");
        return false;
    }
    ESP_LOGD(TAG, "[PERF] camera_keepalive dq=%.2f total=%.2f bytes=%u",
             (t_dq - t0) / 1000.0f,
             (esp_timer_get_time() - t0) / 1000.0f,
             (unsigned)buf.bytesused);
    return true;
}

bool StackChanCamera::StreamCaptures()
{
    if (encoder_thread_.joinable()) {
        encoder_thread_.join();
    }

    if (!streaming_on_ || video_fd_ < 0) {
        return false;
    }

    {
        struct v4l2_buffer buf = {};
        buf.type               = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory             = V4L2_MEMORY_MMAP;
        if (ioctl(video_fd_, VIDIOC_DQBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_DQBUF failed");
            return false;
        }
        {
            // 保存帧副本到PSRAM
            if (frame_.data) {
                heap_caps_free(frame_.data);
                frame_.data   = nullptr;
                frame_.format = 0;
            }
            frame_.len  = buf.bytesused;
            frame_.data = (uint8_t*)heap_caps_malloc(frame_.len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!frame_.data) {
                ESP_LOGE(TAG, "alloc frame copy failed: need allocate %lu bytes", buf.bytesused);
                if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                    ESP_LOGE(TAG, "Cleanup: VIDIOC_QBUF failed");
                }
                return false;
            }

#ifdef CONFIG_XIAOZHI_ENABLE_ROTATE_CAMERA_IMAGE
            ESP_LOGD(TAG, "mmap_buffers_[buf.index].length = %d, sensor_width = %d, sensor_height = %d",
                     mmap_buffers_[buf.index].length, sensor_width_, sensor_height_);
#else
            ESP_LOGD(TAG, "mmap_buffers_[buf.index].length = %d, frame.width = %d, frame.height = %d",
                     mmap_buffers_[buf.index].length, frame_.width, frame_.height);
#endif  // CONFIG_XIAOZHI_ENABLE_ROTATE_CAMERA_IMAGE
            ESP_LOG_BUFFER_HEXDUMP(TAG, mmap_buffers_[buf.index].start, MIN(mmap_buffers_[buf.index].length, 64),
                                   ESP_LOG_DEBUG);

            switch (sensor_format_) {
                case V4L2_PIX_FMT_RGB565:
                case V4L2_PIX_FMT_RGB24:
                case V4L2_PIX_FMT_YUYV:
                case V4L2_PIX_FMT_YUV420:
                case V4L2_PIX_FMT_GREY:
#ifdef CONFIG_XIAOZHI_CAMERA_ALLOW_JPEG_INPUT
                case V4L2_PIX_FMT_JPEG:
#endif  // CONFIG_XIAOZHI_CAMERA_ALLOW_JPEG_INPUT
                    copy_frame_data_by_format(sensor_format_, frame_.data, mmap_buffers_[buf.index].start,
                                              MIN(mmap_buffers_[buf.index].length, frame_.len));
                    frame_.format = sensor_format_;
                    break;
                case V4L2_PIX_FMT_YUV422P: {
                    // This GC0308 module reports YUV422P but actually streams big-endian RGB565:
                    // the raw buffer only decodes correctly as RGB565-BE, and the sensor's nominal
                    // "RGB565" mode (reg 0x24=0xa6) produces corrupt frames while this "YUV422" mode
                    // (0xa2) yields clean RGB565. Treat it exactly like RGB565X — byte-swap BE->LE so
                    // the RGB565_LE downstream paths (preview/rotate/JPEG) get correct colors.
                    auto src16         = (uint16_t*)mmap_buffers_[buf.index].start;
                    auto dst16         = (uint16_t*)frame_.data;
                    size_t pixel_count = (size_t)frame_.width * (size_t)frame_.height;
                    for (size_t i = 0; i < pixel_count; i++) {
                        dst16[i] = __builtin_bswap16(src16[i]);
                    }
                    frame_.format = V4L2_PIX_FMT_RGB565;
                    break;
                }
                case V4L2_PIX_FMT_RGB565X: {
                    // 大端序的 RGB565 需要转换为小端序
                    // 目前 esp_video 的大小端都会返回格式为 RGB565，不会返回格式为 RGB565X，此 case 用于未来版本兼容
                    auto src16         = (uint16_t*)mmap_buffers_[buf.index].start;
                    auto dst16         = (uint16_t*)frame_.data;
                    size_t pixel_count = (size_t)frame_.width * (size_t)frame_.height;
                    for (size_t i = 0; i < pixel_count; i++) {
                        dst16[i] = __builtin_bswap16(src16[i]);
                    }
                    frame_.format = V4L2_PIX_FMT_RGB565;
                    break;
                }
                default:
                    ESP_LOGE(TAG, "unsupported sensor format: 0x%08lx", sensor_format_);
                    if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
                        ESP_LOGE(TAG, "Cleanup: VIDIOC_QBUF failed");
                    }
                    return false;
            }
        }

        if (ioctl(video_fd_, VIDIOC_QBUF, &buf) != 0) {
            ESP_LOGE(TAG, "VIDIOC_QBUF failed");
        }
    }

    return true;
}

bool StackChanCamera::SetHMirror(bool enabled)
{
    if (video_fd_ < 0) return false;
    struct v4l2_ext_controls ctrls = {};
    struct v4l2_ext_control ctrl   = {};
    ctrl.id                        = V4L2_CID_HFLIP;
    ctrl.value                     = enabled ? 1 : 0;
    ctrls.ctrl_class               = V4L2_CTRL_CLASS_USER;
    ctrls.count                    = 1;
    ctrls.controls                 = &ctrl;
    if (ioctl(video_fd_, VIDIOC_S_EXT_CTRLS, &ctrls) != 0) {
        ESP_LOGE(TAG, "set HFLIP failed");
        return false;
    }
    return true;
}

bool StackChanCamera::SetVFlip(bool enabled)
{
    if (video_fd_ < 0) return false;
    struct v4l2_ext_controls ctrls = {};
    struct v4l2_ext_control ctrl   = {};
    ctrl.id                        = V4L2_CID_VFLIP;
    ctrl.value                     = enabled ? 1 : 0;
    ctrls.ctrl_class               = V4L2_CTRL_CLASS_USER;
    ctrls.count                    = 1;
    ctrls.controls                 = &ctrl;
    if (ioctl(video_fd_, VIDIOC_S_EXT_CTRLS, &ctrls) != 0) {
        ESP_LOGE(TAG, "set VFLIP failed");
        return false;
    }
    return true;
}

/**
 * @brief 将摄像头捕获的图像发送到远程服务器进行AI分析和解释
 *
 * 该函数将当前摄像头缓冲区中的图像编码为JPEG格式，并通过HTTP POST请求
 * 以multipart/form-data的形式发送到指定的解释服务器。服务器将根据提供的
 * 问题对图像进行AI分析并返回结果。
 *
 * 实现特点：
 * - 使用独立线程编码JPEG，与主线程分离
 * - 采用分块传输编码(chunked transfer encoding)优化内存使用
 * - 通过队列机制实现编码线程和发送线程的数据同步
 * - 支持设备ID、客户端ID和认证令牌的HTTP头部配置
 *
 * @param question 要向AI提出的关于图像的问题，将作为表单字段发送
 * @return std::string 服务器返回的JSON格式响应字符串
 *         成功时包含AI分析结果，失败时包含错误信息
 *         格式示例：{"success": true, "result": "分析结果"}
 *                  {"success": false, "message": "错误信息"}
 *
 * @note 调用此函数前必须先调用SetExplainUrl()设置服务器URL
 * @note 函数会等待之前的编码线程完成后再开始新的处理
 * @warning 如果摄像头缓冲区为空或网络连接失败，将返回错误信息
 */
std::string StackChanCamera::Explain(const std::string& question)
{
    // If a host installed an explain delegate (e.g. the Grok realtime protocol's
    // vision backend), let it describe the just-captured frame instead of POSTing
    // to explain_url_. This keeps the capture/confirm flow here as the single
    // source while the description is produced by whatever vision API the host uses.
    if (explain_delegate_) {
        std::string description;
        if (explain_delegate_(question, description)) {
            return description;
        }
        // Delegate failed; fall through to the built-in explain_url path below.
    }

    if (explain_url_.empty()) {
        throw std::runtime_error("Image explain URL or token is not set");
    }

    // 创建局部的 JPEG 队列, 40 entries is about to store 512 * 40 = 20480 bytes of JPEG data
    QueueHandle_t jpeg_queue = xQueueCreate(40, sizeof(JpegChunk));
    if (jpeg_queue == nullptr) {
        ESP_LOGE(TAG, "Failed to create JPEG queue");
        throw std::runtime_error("Failed to create JPEG queue");
    }

    // We spawn a thread to encode the image to JPEG using optimized encoder (cost about 500ms and 8KB SRAM)
    encoder_thread_ = std::thread([this, jpeg_queue]() {
        uint16_t w             = frame_.width ? frame_.width : 320;
        uint16_t h             = frame_.height ? frame_.height : 240;
        v4l2_pix_fmt_t enc_fmt = jpeg_encode_format_for(frame_.format);
        bool ok                = image_to_jpeg_cb(
                           frame_.data, frame_.len, w, h, enc_fmt, 80,
                           [](void* arg, size_t index, const void* data, size_t len) -> size_t {
                auto jpeg_queue = static_cast<QueueHandle_t>(arg);
                JpegChunk chunk = {.data = nullptr, .len = len};
                if (index == 0 && data != nullptr && len > 0) {
                    chunk.data = (uint8_t*)heap_caps_aligned_alloc(16, len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                    if (chunk.data == nullptr) {
                        ESP_LOGE(TAG, "Failed to allocate %zu bytes for JPEG chunk", len);
                        chunk.len = 0;
                    } else {
                        memcpy(chunk.data, data, len);
                    }
                } else {
                    chunk.len = 0;  // Sentinel or error
                }
                xQueueSend(jpeg_queue, &chunk, portMAX_DELAY);
                return len;
                           },
                           jpeg_queue);

        if (!ok) {
            JpegChunk chunk = {.data = nullptr, .len = 0};
            xQueueSend(jpeg_queue, &chunk, portMAX_DELAY);
        }
    });

    auto network = Board::GetInstance().GetNetwork();
    auto http    = network->CreateHttp(3);
    // 构造multipart/form-data请求体
    std::string boundary = "----ESP32_CAMERA_BOUNDARY";

    // 配置HTTP客户端，使用分块传输编码
    http->SetHeader("Device-Id", SystemInfo::GetMacAddress().c_str());
    http->SetHeader("Client-Id", Board::GetInstance().GetUuid().c_str());
    if (!explain_token_.empty()) {
        http->SetHeader("Authorization", "Bearer " + explain_token_);
    }
    http->SetHeader("Content-Type", "multipart/form-data; boundary=" + boundary);
    http->SetHeader("Transfer-Encoding", "chunked");
    if (!http->Open("POST", explain_url_)) {
        ESP_LOGE(TAG, "Failed to connect to explain URL");
        // Clear the queue
        encoder_thread_.join();
        JpegChunk chunk;
        while (xQueueReceive(jpeg_queue, &chunk, portMAX_DELAY) == pdPASS) {
            if (chunk.data != nullptr) {
                heap_caps_free(chunk.data);
            } else {
                break;
            }
        }
        vQueueDelete(jpeg_queue);
        throw std::runtime_error("Failed to connect to explain URL");
    }

    {
        // 第一块：question字段
        std::string question_field;
        question_field += "--" + boundary + "\r\n";
        question_field += "Content-Disposition: form-data; name=\"question\"\r\n";
        question_field += "\r\n";
        question_field += question + "\r\n";
        http->Write(question_field.c_str(), question_field.size());
    }
    {
        // 第二块：文件字段头部
        std::string file_header;
        file_header += "--" + boundary + "\r\n";
        file_header += "Content-Disposition: form-data; name=\"file\"; filename=\"camera.jpg\"\r\n";
        file_header += "Content-Type: image/jpeg\r\n";
        file_header += "\r\n";
        http->Write(file_header.c_str(), file_header.size());
    }

    // 第三块：JPEG数据
    size_t total_sent   = 0;
    bool saw_terminator = false;
    while (true) {
        JpegChunk chunk;
        if (xQueueReceive(jpeg_queue, &chunk, portMAX_DELAY) != pdPASS) {
            ESP_LOGE(TAG, "Failed to receive JPEG chunk");
            break;
        }
        if (chunk.data == nullptr) {
            saw_terminator = true;
            break;  // The last chunk
        }
        http->Write((const char*)chunk.data, chunk.len);
        total_sent += chunk.len;
        heap_caps_free(chunk.data);
    }
    // Wait for the encoder thread to finish
    encoder_thread_.join();
    // 清理队列
    vQueueDelete(jpeg_queue);

    if (!saw_terminator || total_sent == 0) {
        ESP_LOGE(TAG, "JPEG encoder failed or produced empty output");
        throw std::runtime_error("Failed to encode image to JPEG");
    }

    {
        // 第四块：multipart尾部
        std::string multipart_footer;
        multipart_footer += "\r\n--" + boundary + "--\r\n";
        http->Write(multipart_footer.c_str(), multipart_footer.size());
    }
    // 结束块
    http->Write("", 0);

    if (http->GetStatusCode() != 200) {
        ESP_LOGE(TAG, "Failed to upload photo, status code: %d", http->GetStatusCode());
        throw std::runtime_error("Failed to upload photo");
    }

    std::string result = http->ReadAll();
    http->Close();

    // Get remain task stack size
    size_t remain_stack_size = uxTaskGetStackHighWaterMark(nullptr);
    ESP_LOGI(TAG, "Explain image size=%d bytes, compressed size=%d, remain stack size=%d, question=%s\n%s",
             (int)frame_.len, (int)total_sent, (int)remain_stack_size, question.c_str(), result.c_str());
    return result;
}
