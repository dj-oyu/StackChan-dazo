#pragma once
#include "sdkconfig.h"

#ifndef CONFIG_IDF_TARGET_ESP32
#include <lvgl.h>
#include <thread>
#include <memory>
#include <vector>
#include <functional>

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "camera.h"
#include "jpg/image_to_jpeg.h"
#include "esp_video_init.h"

struct JpegChunk {
    uint8_t* data;
    size_t len;
};

class StackChanCamera : public Camera {
private:
    struct FrameBuffer {
        uint8_t* data         = nullptr;
        size_t len            = 0;
        uint16_t width        = 0;
        uint16_t height       = 0;
        v4l2_pix_fmt_t format = 0;
    } frame_;
    v4l2_pix_fmt_t sensor_format_ = 0;
#ifdef CONFIG_XIAOZHI_ENABLE_ROTATE_CAMERA_IMAGE
    uint16_t sensor_width_  = 0;
    uint16_t sensor_height_ = 0;
#endif  // CONFIG_XIAOZHI_ENABLE_ROTATE_CAMERA_IMAGE
    int video_fd_      = -1;
    bool streaming_on_ = false;
    struct MmapBuffer {
        void* start   = nullptr;
        size_t length = 0;
    };
    std::vector<MmapBuffer> mmap_buffers_;
    std::string explain_url_;
    std::string explain_token_;
    std::thread encoder_thread_;

    // Grab one validated frame into frame_ (no shutter, no preview). Shared by both
    // Capture() overloads. warmup_frames extra frames are dequeued+discarded first (photos
    // use 2 to settle exposure; continuous tracking uses 0). Returns false on failure.
    bool captureFrame(int warmup_frames);
    // Render the current frame_ to the on-screen color preview (default photo path).
    // Returns false if the preview could not be built (mirrors the old Capture() result).
    bool renderPreview();

public:
    StackChanCamera(const esp_video_init_config_t& config);
    ~StackChanCamera();

    virtual void SetExplainUrl(const std::string& url, const std::string& token);
    // Called with the freshly captured frame (RGB565) while it is still valid. Lets a
    // caller process a frame without Capture's built-in side effects.
    using FrameHandler = std::function<void(const uint8_t* rgb565, int width, int height, int v4l2_format)>;

    // Photo/vision capture: plays the shutter sound and renders the on-screen color preview.
    virtual bool Capture() override;
    // Tracking capture: grabs a frame and hands it to `forward` while frame_ is still valid,
    // with NO shutter sound and NO built-in preview render. The caller decides what to do
    // (run detection, draw its own grayscale preview, ...), so the two never fight over the
    // preview lv_image.
    bool Capture(const FrameHandler& forward);
    virtual bool EncodeToJpegDataUri(std::string& data_uri, int quality = 80) override;
    bool DumpRawCaptureToLog();
    bool StreamCaptures();

    // 翻转控制函数
    virtual bool SetHMirror(bool enabled) override;
    virtual bool SetVFlip(bool enabled) override;
    virtual std::string Explain(const std::string& question);

    const uint8_t* GetFrameData()
    {
        return frame_.data;
    }
    size_t GetFrameSize()
    {
        return frame_.len;
    }
    int GetFrameWidth()
    {
        return frame_.width;
    }
    int GetFrameHeight()
    {
        return frame_.height;
    }
    int GetFrameFormat()
    {
        return frame_.format;
    }
};

#endif  // ndef CONFIG_IDF_TARGET_ESP32
