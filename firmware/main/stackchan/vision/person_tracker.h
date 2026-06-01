/*
 * SPDX-FileCopyrightText: 2026 dj-oyu
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <atomic>
#include <cstdint>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace stackchan::vision {

/**
 * @brief Continuous human-presence tracker.
 *
 * A dedicated FreeRTOS task captures camera frames and runs the UHD
 * (ultra-lightweight human detection) esp-dl model, then publishes the detected
 * person's offset from the frame center. PersonTrackModifier consumes that offset
 * on the avatar/servo update thread to aim the head, so the heavy inference never
 * runs on the UI thread and only small atomics cross the thread boundary.
 *
 * Detection is "person" (whole body), not face: it keeps working when the subject
 * faces away or is far, which is what we want for "turn toward the person".
 */
class PersonTracker {
public:
    struct Target {
        uint32_t seq;           // increments once per processed frame
        bool found;             // a person was detected on the latest frame
        float err_x;            // [-0.5, 0.5] person-center horizontal offset (+ = right of center)
        float err_y;            // [-0.5, 0.5] person-center vertical offset (+ = below center)
        float score;            // detection confidence of the chosen box
        uint32_t last_seen_ms;  // millis() of the last positive detection
    };

    static PersonTracker& instance();

    /// Spawn the detection task. Idempotent; safe to call from startXiaozhi().
    void begin();

    void setEnabled(bool e) { enabled_.store(e); }
    bool enabled() const { return enabled_.load(); }

    // Debug: draw the camera frame (grayscale L8, half the RGB565 bandwidth) with the
    // detected bounding box onto the screen. Useful for verifying detection and tuning.
    void setPreviewEnabled(bool e) { preview_enabled_.store(e); }
    bool previewEnabled() const { return preview_enabled_.load(); }

    /// Set by the modifier while the head is actively chasing a person. Idle
    /// motion checks this and stands down so the two don't fight.
    void setEngaged(bool e) { engaged_.store(e); }

    /// Explicit task on/off, driven by the agent conversation state machine (NOT polled inside
    /// the loop): false on wake-word/conversation start (the task stands down — hides preview,
    /// reports no target, and blocks); true on conversation end / return to idle (the task
    /// resumes UHD detection + preview).
    void setActive(bool active);
    bool engaged() const { return engaged_.load(); }

    Target snapshot() const;

private:
    PersonTracker() = default;
    static void taskTrampoline(void* arg);
    void taskLoop();

    // Detection-preview double buffer (L8 mosaic). The task (single producer) writes the BACK
    // buffer and publishes a BORROWED reference to LVGL; the FRONT buffer (currently shown) is
    // never written, so no per-frame malloc/free and no torn frame. Allocated once on first use
    // and kept for the process (this is a singleton task). The preview dims are constant
    // (sensor / kPreviewDownsample), so the size never grows after the first allocation — hence
    // it is safe to (re)allocate only while nothing is borrowed. back = preview_buf_[front ^ 1].
    uint8_t* ensurePreviewBackBuffer(size_t n);
    uint8_t* preview_buf_[2]   = {nullptr, nullptr};
    size_t   preview_buf_size_ = 0;
    int      preview_front_idx_ = 0;

    std::atomic<bool> started_{false};
    std::atomic<bool> enabled_{true};
    // Conversation gate (see setActive). Starts inactive: after building the detector, the task
    // blocks until the agent reaches idle (STANDBY) and calls setActive(true).
    std::atomic<bool> active_{false};
    TaskHandle_t task_handle_{nullptr};
    std::atomic<bool> engaged_{false};
    std::atomic<bool> preview_enabled_{true};

    std::atomic<uint32_t> seq_{0};
    std::atomic<bool> found_{false};
    std::atomic<float> err_x_{0.f};
    std::atomic<float> err_y_{0.f};
    std::atomic<float> score_{0.f};
    std::atomic<uint32_t> last_seen_ms_{0};
};

}  // namespace stackchan::vision
