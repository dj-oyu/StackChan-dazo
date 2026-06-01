/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <cstdint>
#include <lvgl.h>
#include <driver/i2c_master.h>
#include <string_view>
#include <mutex>

class StackChanCamera;

namespace hal_bridge {

struct TouchPoint_t {
    int num = 0;
    int x   = -1;
    int y   = -1;
};

struct Data_t {
    TouchPoint_t touchPoint;
    bool isXiaozhiMode              = false;
    bool isXiaozhiModeToggleEnabled = false;
};

struct XiaozhiConfig_t {
    uint32_t idleShutdownTimeSeconds = 600;
    bool allowShutdownWhenCharging   = false;
    uint8_t idleRandomMovementLevel  = 2;
};

void lock();
void unlock();
Data_t& get_data();

void set_touch_point(int num, int x, int y);
TouchPoint_t get_touch_point();

bool is_xiaozhi_mode();
void set_xiaozhi_mode(bool mode);
void toggle_xiaozhi_chat_state();

void disply_lvgl_lock();
void disply_lvgl_unlock();
lv_disp_t* display_get_lvgl_display();

void xiaozhi_board_init();
void start_xiaozhi_app();
bool is_xiaozhi_ready();
bool is_xiaozhi_idle();
XiaozhiConfig_t get_xiaozhi_config();
void set_xiaozhi_config(const XiaozhiConfig_t& config);

i2c_master_bus_handle_t board_get_i2c_bus();
StackChanCamera* board_get_camera();

// Serializes camera frame grabs. The V4L2 device backing StackChanCamera can only
// be dequeued from one place at a time, and Capture() frees/reallocs the frame
// buffer, so the continuous person-tracking task and the on-demand photo/vision
// path (look_and_take_photo) must take this around Capture() (and any use of the
// captured frame that must survive the next grab).
std::mutex& camera_capture_mutex();

// Detection preview (debug). Shows a grayscale (LV_COLOR_FORMAT_L8) camera frame with
// the person bounding box on the avatar screen. l8_data (width*height bytes) is BORROWED,
// not owned: the caller keeps ownership and must keep it valid and unwritten until the next
// publish/hide (PersonTracker satisfies this with a fixed double buffer). Not freed here.
// face_overlay=true composites the real avatar face over the camera (the avatar's black
// background is masked transparent and it is lifted above the camera) as the lock indicator;
// false shows the plain camera mosaic.
void board_show_detection_preview(void* l8_data, int width, int height, bool face_overlay);
// Best-effort publish for the detection hot path: acquires the LVGL lock with a short timeout and
// returns false (nothing published) if the renderer is busy, so the caller never blocks. Same
// borrowed-buffer contract as board_show_detection_preview. timeout_ms is passed through to the
// LVGL lock (a small positive value, NOT 0 — lvgl_port_lock(0) waits forever).
bool board_try_show_detection_preview(void* l8_data, int width, int height, bool face_overlay, int timeout_ms);
void board_hide_detection_preview();
// Turn the UHD person-tracking task on/off. Called from the display state machine: false while a
// conversation is active (suspends UHD + preview, freeing the bus/CPU for audio), true when the
// agent is idle (resumes them). Decouples the policy (conversation state) from person_tracker's loop.
void board_set_person_tracking_active(bool active);
int board_get_battery_level();
bool board_is_battery_charging();
void board_set_backlight_brightness(uint8_t brightness, bool permanent = false);
uint8_t board_get_backlight_brightness();
void board_set_speaker_volume(uint8_t volume, bool permanent = false);
uint8_t board_get_speaker_volume();

void app_play_sound(const std::string_view& sound);

// True while the head servos are mid-move. Lets audio-side code (e.g. the idle
// music survey / future beat detector) ignore frames contaminated by servo noise
// using the known motion state instead of trying to detect it acoustically.
// May query servo hardware. Do not call from audio_input.
bool servo_is_moving();
// Non-blocking commanded-motion state. Safe to call from audio_input.
bool servo_commanded_motion_active();

// Beat-detector state shared from the audio task (producer) to the stackchan update
// task (consumer, drives the LED pulse). Beats occur at anchor_us + k*period_us.
struct BeatState {
    int64_t anchor_us = 0;   // time of a recent beat (phase reference, esp_timer us)
    int64_t period_us = 0;   // beat period in microseconds
    bool locked = false;     // true while a stable tempo is tracked
    float confidence = 0.0f; // 0..1 tempo lock confidence (drives LED brightness)
};
void beat_publish(int64_t anchor_us, int64_t period_us, bool locked, float confidence);
BeatState beat_get();

}  // namespace hal_bridge
