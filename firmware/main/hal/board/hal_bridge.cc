/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "hal_bridge.h"
#include "stackchan_display.h"
#include <esp_log.h>
#include <esp_err.h>
#include <esp_timer.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <driver/gpio.h>
#include <esp_event.h>
#include <application.h>
#include <board.h>
#include <display.h>
#include <lvgl_display.h>
#include <lvgl_image.h>
#include <stackchan/stackchan.h>
#include <stackchan/vision/person_tracker.h>
#include <esp_heap_caps.h>
#include <memory>
#include <mutex>
#include <assets.h>
#include <settings.h>

static constexpr std::string_view _xiaozhi_config_nvs_ns                           = "xiaozhi";
static constexpr std::string_view _xiaozhi_config_idle_shutdown_time_key           = "idle_sec";
static constexpr std::string_view _xiaozhi_config_allow_shutdown_when_charging_key = "ext_pwr";
static constexpr std::string_view _xiaozhi_config_idle_random_movement_key         = "idle_lv";

namespace hal_bridge {

/* -------------------------------------------------------------------------- */
/*                            State and touch point                           */
/* -------------------------------------------------------------------------- */

static std::mutex _mutex;
static Data_t _data;

void lock()
{
    _mutex.lock();
}

void unlock()
{
    _mutex.unlock();
}

Data_t& get_data()
{
    return _data;
}

void set_touch_point(int num, int x, int y)
{
    std::lock_guard<std::mutex> lock(_mutex);
    _data.touchPoint.num = num;
    _data.touchPoint.x   = x;
    _data.touchPoint.y   = y;
}

TouchPoint_t get_touch_point()
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _data.touchPoint;
}

bool is_xiaozhi_mode()
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _data.isXiaozhiMode;
}

void set_xiaozhi_mode(bool mode)
{
    std::lock_guard<std::mutex> lock(_mutex);
    _data.isXiaozhiMode = mode;
}

/* -------------------------------------------------------------------------- */
/*                                   Display                                  */
/* -------------------------------------------------------------------------- */
#define DISPLAY_TYPE StackChanAvatarDisplay

lv_disp_t* display_get_lvgl_display()
{
    auto display = static_cast<DISPLAY_TYPE*>(Board::GetInstance().GetDisplay());
    return display->GetLvglDisplay();
}

void disply_lvgl_lock()
{
    auto display = static_cast<DISPLAY_TYPE*>(Board::GetInstance().GetDisplay());
    display->LvglLock();
}

void disply_lvgl_unlock()
{
    auto display = static_cast<DISPLAY_TYPE*>(Board::GetInstance().GetDisplay());
    display->LvglUnlock();
}

/* -------------------------------------------------------------------------- */
/*                                 Application                                */
/* -------------------------------------------------------------------------- */

void xiaozhi_board_init()
{
    // Init board
    Board::GetInstance();
}

void start_xiaozhi_app()
{
    set_xiaozhi_mode(true);

    // Initialize and run the application
    auto& app = Application::GetInstance();
    app.Initialize();
    app.Run();  // This function runs the main event loop and never returns
}

XiaozhiConfig_t get_xiaozhi_config()
{
    XiaozhiConfig_t config;

    Settings settings(_xiaozhi_config_nvs_ns.data(), false);
    config.idleShutdownTimeSeconds = settings.GetInt(_xiaozhi_config_idle_shutdown_time_key.data(),
                                                     static_cast<int>(config.idleShutdownTimeSeconds));
    config.allowShutdownWhenCharging =
        settings.GetBool(_xiaozhi_config_allow_shutdown_when_charging_key.data(), config.allowShutdownWhenCharging);
    config.idleRandomMovementLevel =
        settings.GetInt(_xiaozhi_config_idle_random_movement_key.data(), config.idleRandomMovementLevel);

    return config;
}

void set_xiaozhi_config(const XiaozhiConfig_t& config)
{
    Settings settings(_xiaozhi_config_nvs_ns.data(), true);
    settings.SetInt(_xiaozhi_config_idle_shutdown_time_key.data(), config.idleShutdownTimeSeconds);
    settings.SetBool(_xiaozhi_config_allow_shutdown_when_charging_key.data(), config.allowShutdownWhenCharging);
    settings.SetInt(_xiaozhi_config_idle_random_movement_key.data(), config.idleRandomMovementLevel);
}

void app_play_sound(const std::string_view& sound)
{
    auto& app = Application::GetInstance();
    app.PlaySound(sound);
}

std::mutex& camera_capture_mutex()
{
    static std::mutex _camera_capture_mutex;
    return _camera_capture_mutex;
}

void board_show_detection_preview(void* l8_data, int width, int height, bool face_overlay)
{
    const int64_t t0 = esp_timer_get_time();
    auto* disp = dynamic_cast<StackChanAvatarDisplay*>(Board::GetInstance().GetDisplay());
    if (disp == nullptr || l8_data == nullptr) {
        return;  // l8_data is borrowed (caller-owned); nothing to free here.
    }
    // L8 = 1 byte/pixel; stride == width. l8_data is BORROWED: the caller (PersonTracker) owns it
    // as one half of a fixed double buffer and guarantees it stays valid and unwritten until the
    // next publish, so the preview wraps it in a non-owning LvglBorrowedImage (no free on replace).
    size_t size = static_cast<size_t>(width) * static_cast<size_t>(height);
    auto image  = std::make_unique<LvglBorrowedImage>(l8_data, size, width, height, width, LV_COLOR_FORMAT_L8);
    // SetDetectionPreviewImage takes the display lock itself (DisplayLockGuard); do NOT wrap it
    // in disply_lvgl_lock() too, or we risk a double-lock hang. It also applies the overlay mode
    // in the same critical section so z-order/size only change on mode transitions.
    const int64_t t_set0 = esp_timer_get_time();
    disp->SetDetectionPreviewImage(std::move(image), face_overlay);
    const int64_t t_set1 = esp_timer_get_time();
    ESP_LOGI("hal_bridge",
             "[PERF] detection_preview alloc_wrap=%.2f display_set=%.2f total=%.2f size=%dx%d overlay=%d",
             (t_set0 - t0) / 1000.0f,
             (t_set1 - t_set0) / 1000.0f,
             (t_set1 - t0) / 1000.0f,
             width,
             height,
             (int)face_overlay);
}

bool board_try_show_detection_preview(void* l8_data, int width, int height, bool face_overlay, int timeout_ms)
{
    const int64_t t0 = esp_timer_get_time();
    auto* disp = dynamic_cast<StackChanAvatarDisplay*>(Board::GetInstance().GetDisplay());
    if (disp == nullptr || l8_data == nullptr) {
        return false;  // l8_data is borrowed (caller-owned); nothing to free here.
    }
    // Same borrowed-buffer wrap as board_show_detection_preview (no free on replace).
    size_t size = static_cast<size_t>(width) * static_cast<size_t>(height);
    auto image  = std::make_unique<LvglBorrowedImage>(l8_data, size, width, height, width, LV_COLOR_FORMAT_L8);
    const int64_t t_set0 = esp_timer_get_time();
    const bool published = disp->TrySetDetectionPreviewImage(std::move(image), face_overlay, timeout_ms);
    const int64_t t_set1 = esp_timer_get_time();
    ESP_LOGI("hal_bridge",
             "[PERF] detection_preview alloc_wrap=%.2f display_set=%.2f total=%.2f size=%dx%d overlay=%d published=%d",
             (t_set0 - t0) / 1000.0f,
             (t_set1 - t_set0) / 1000.0f,
             (t_set1 - t0) / 1000.0f,
             width,
             height,
             (int)face_overlay,
             (int)published);
    return published;
}

void board_hide_detection_preview()
{
    auto* disp = dynamic_cast<StackChanAvatarDisplay*>(Board::GetInstance().GetDisplay());
    if (disp == nullptr) {
        return;
    }
    disp->SetDetectionPreviewImage(nullptr, false);
}

void board_set_person_tracking_active(bool active)
{
    stackchan::vision::PersonTracker::instance().setActive(active);
}

bool servo_is_moving()
{
    return GetStackChan().motion().isMoving();
}

bool servo_commanded_motion_active()
{
    return GetStackChan().motion().isCommandedMotionActive();
}

static BeatState s_beat_state;
static std::mutex s_beat_mutex;

void beat_publish(int64_t anchor_us, int64_t period_us, bool locked, float confidence)
{
    std::lock_guard<std::mutex> lock(s_beat_mutex);
    s_beat_state.anchor_us  = anchor_us;
    s_beat_state.period_us  = period_us;
    s_beat_state.locked     = locked;
    s_beat_state.confidence = confidence;
}

BeatState beat_get()
{
    std::lock_guard<std::mutex> lock(s_beat_mutex);
    return s_beat_state;
}

}  // namespace hal_bridge
