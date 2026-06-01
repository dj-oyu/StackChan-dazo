/*
 * SPDX-FileCopyrightText: 2026 dj-oyu
 *
 * SPDX-License-Identifier: MIT
 */
#include "person_tracker.h"

#include "hal/hal.h"
#include "hal/board/hal_bridge.h"
#include "hal/board/stackchan_camera.h"
#include "stackchan/stackchan.h"

#include "uhd_detect.hpp"
#include "dl_image_define.hpp"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_log.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <settings.h>

#include <algorithm>
#include <cmath>
#include <mutex>

namespace stackchan::vision {

namespace {
constexpr char TAG[] = "PersonTracker";

// Score gate. NOTE: on-device this UHD export's score is effectively BINARY — a detected
// box reads ~0.27 (sigmoid(-1)) and "nothing" reads 0.00 (the quality head doesn't give a
// usable confidence gradient). So this threshold only needs to sit between 0 and 0.27 to
// accept detections; it can't rank good vs weak ones. False positives are instead damped by
// the consecutive-frame debounce below. The box *coordinates* are reliable, so head aiming
// (box center) works fine.
constexpr float kAimScoreThr    = 0.15f;  // accept boxes at/above this (person ~0.27; FPs rejected by association, not score)
constexpr float kDetectScoreThr = 0.15f;  // model's internal box filter (default)
// Data association: once locked onto a target, only accept a box whose center is within this
// distance of the tracked position. This follows the SAME person frame-to-frame and ignores
// false-positive boxes that pop up elsewhere (which otherwise look like "fast movement").
constexpr float kAssocGatePx     = 90.f;  // max per-frame target jump (320x240 frame)
constexpr int kReacquireMissDet  = 25;    // drop the lock after this many unassociated detections (~3 s)
// Inter-loop idle. The detection cadence is dominated by the inference itself (detect_assoc
// ~130 ms when the system is quiet, ballooning to 200-300 ms under core-0 load via shared
// memory-bus contention) plus the periodic preview publish, so this delay is NOT the binding
// constraint — measured best/median period was ~160/410 ms. Trimmed modestly from 120 to 80 ms
// to claw back a little idle on quiet frames while keeping enough yield that the lower-priority
// person_track task (core 1, pri 2) hands core 1 back to imu/headtouch/touch/stackchan_update,
// preserving servo/LVGL smoothness.
constexpr uint32_t kPeriodMs = 80;

// Static-target blacklist. When the modifier judges the locked box static (a wall/furniture) it
// calls rejectCurrentTarget(); we then drop the lock AND ignore any box whose center lands within
// kBlacklistRadiusPx of the rejected position for kBlacklistMs. Without this the stationary box —
// always present, always inside the association gate — would be re-selected (largest box) and
// re-locked within a few frames, so a real person elsewhere is never noticed. The blacklist is
// spatial (not a blanket mute): a person who appears AWAY from the furniture is acquired at once.
constexpr float kBlacklistRadiusPx = 90.f;
constexpr uint32_t kBlacklistMs    = 6000;

// Lock-confirmation debounce. Before locking onto a NEW target, require this many consecutive
// frames each producing a box near the same spot. A real person yields a spatially stable box
// frame-to-frame; transient false positives (e.g. amplified sensor noise in a dark room) jump
// around and never confirm, so no box is drawn and the head doesn't chase them.
constexpr int kConfirmHits = 3;

// Aim point inside the detected box, as a fraction of box height from the top. The box
// is a whole-person/upper-body box; aiming at its geometric center makes Stack-chan stare
// at the chest, and at close range (box fills the frame) the center sits at the frame
// center so the error collapses to ~0 and the head never looks up at the face. Biasing the
// aim toward the top targets the head/face — exactly the "desktop, looking up at me" case.
constexpr float kAimHeadFrac = 0.25f;

// Auto-brightness for detection. Looking up at a backlit user (ceiling light / window
// behind them) makes the GC0308 underexpose the face; the binary detector then reads
// "nothing". When the frame's mean luma is below kTargetLuma we brighten a copy toward it
// (gain capped at kMaxGain) and run detection — and preview — on that brighter copy.
constexpr int kTargetLuma  = 110;
constexpr float kMaxGain   = 3.0f;
// Darkness floor: below this mean luma the scene is effectively black. NOTE the GC0308 has a
// non-zero black level (~25 in the dark) plus AGC, so mean luma alone does NOT reveal darkness
// — hence the flatness gate below is the primary signal; this only catches a true ~0 frame.
constexpr int kDarkLuma = 8;
// Flatness gate (the real darkness/cover detector). A dark or lens-covered frame is nearly
// uniform (low luma std-dev); the detector then hallucinates a stable "default" box on the
// featureless field (observed: a fixed score-0.50 box). A real scene — even a dim one — has
// structure, so its std-dev is far higher. Below this std-dev we treat the frame as
// featureless and skip detection. (Measured dark std-dev is only a few counts.)
constexpr int kFlatStd = 10;
constexpr uint32_t kDarkLogIntervalMs = 3000;
constexpr int kDetectInputSize = 64;
// Preview-publish cadence, counted in DETECTION FRAMES (publish the on-screen mosaic every Nth
// detection), NOT a wall-clock interval. A `now - last >= ms` timer drifts with the variable loop
// period (a slow, contended loop and a fast one are treated identically, so the preview rate
// wanders and — when the loop period exceeds the interval — *every* loop becomes a heavy publish,
// defeating the throttle). Counting frames makes the heavy publish land on a fixed 1-in-N share of
// loops regardless of timing. N=3 -> ~1/3 of loops pay the LVGL publish; the rest are cheap
// detect-only frames. (preview is also force-shown immediately whenever it is not currently on
// screen, e.g. first frame / after a dark-scene hide, independent of the counter.)
constexpr int kPreviewEveryNFrames = 3;

// Try-lock timeout for the best-effort preview publish. The detect task (core1, pri 2) must never
// block on the LVGL lock held by the lvgl_port render task (core1, pri 1) mid-render+flush — that
// stall (~165ms measured) is the median killer. A tiny positive timeout makes the publish a real
// try-lock (lvgl_port_lock(0) would wait FOREVER); if LVGL is busy we skip this frame and keep
// detecting. Self-balancing: sparse publishes keep LVGL idle, so the try usually succeeds.
constexpr int kPreviewLockTimeoutMs = 2;

// Mean + std-dev of luma over a coarse subsample of an RGB565-LE frame (cheap; the
// darkness/flatness signal when the preview is off so build_gray_preview doesn't run).
// When `swap` is set the source is big-endian RGB565 (raw mmap, no copy-time byteswap); each
// 16-bit pixel is read as (lo<<8)|hi so the extracted R/G/B are bit-identical to the post-byteswap
// little-endian frame the copy path used to produce.
static inline uint16_t rgb565_read(const uint16_t* p, int i, bool swap)
{
    const uint8_t* b = reinterpret_cast<const uint8_t*>(p) + static_cast<size_t>(i) * 2;
    return swap ? static_cast<uint16_t>((b[0] << 8) | b[1]) : static_cast<uint16_t>(b[0] | (b[1] << 8));
}

void frame_luma_stats(const uint8_t* rgb565, int w, int h, int* out_mean, int* out_std, bool swap)
{
    const uint16_t* src = reinterpret_cast<const uint16_t*>(rgb565);
    constexpr int step  = 16;  // ~1/256 of pixels
    uint32_t sum        = 0;
    uint64_t sum_sq     = 0;
    int cnt             = 0;
    for (int y = 0; y < h; y += step) {
        const uint16_t* row = src + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; x += step) {
            uint16_t px = rgb565_read(row, x, swap);
            int r       = ((px >> 11) & 0x1F) << 3;
            int g       = ((px >> 5) & 0x3F) << 2;
            int b       = (px & 0x1F) << 3;
            int luma    = (r * 77 + g * 150 + b * 29) >> 8;
            sum += static_cast<uint32_t>(luma);
            sum_sq += static_cast<uint64_t>(luma) * luma;
            ++cnt;
        }
    }
    if (cnt <= 0) {
        *out_mean = 128;
        *out_std  = 99;
        return;
    }
    double m  = static_cast<double>(sum) / cnt;
    double var = static_cast<double>(sum_sq) / cnt - m * m;
    *out_mean = static_cast<int>(m);
    *out_std  = static_cast<int>(std::sqrt(var > 0 ? var : 0.0));
}

// Resize RGB565-LE to the UHD model's native square input, applying gain while writing the
// small buffer. UHD was trained on aspect-ratio-ignored 64x64 frames, so this intentionally
// stretches the camera frame instead of letterboxing it.
void build_detector_input_rgb565(const uint8_t* src_b, int src_w, int src_h, uint16_t* dst, int dst_size, float gain,
                                 bool swap)
{
    const uint16_t* src = reinterpret_cast<const uint16_t*>(src_b);
    for (int y = 0; y < dst_size; ++y) {
        const int sy = y * src_h / dst_size;
        const uint16_t* row = src + static_cast<size_t>(sy) * src_w;
        uint16_t* drow      = dst + static_cast<size_t>(y) * dst_size;
        for (int x = 0; x < dst_size; ++x) {
            const int sx = x * src_w / dst_size;
            uint16_t px  = rgb565_read(row, sx, swap);
            int r        = std::min(31, static_cast<int>(((px >> 11) & 0x1F) * gain + 0.5f));
            int g        = std::min(63, static_cast<int>(((px >> 5) & 0x3F) * gain + 0.5f));
            int b        = std::min(31, static_cast<int>((px & 0x1F) * gain + 0.5f));
            drow[x]      = static_cast<uint16_t>((r << 11) | (g << 5) | b);
        }
    }
}

// Preview downsample factor. The RGB565 frame is reduced to (w/N)x(h/N) 8-bit
// grayscale (L8) and the display scales it back up (mosaic look). N=4 turns a
// 320x240 RGB565 frame (150 KB) into an 80x60 L8 buffer (4.7 KB) — ~1/32 the data
// and ~1/16 the per-pixel conversion work.
constexpr int kPreviewDownsample = 4;

// Downsample+convert an RGB565-LE frame to a freshly heap_caps-allocated L8 grayscale
// buffer (nearest-neighbor sampling). Output dims via out_w/out_h. As a free by-product of
// the per-pixel luma conversion, the mean luma over the downsampled set (~1/ds^2 of the
// frame = our whole-frame brightness estimate) is returned via out_mean_luma — this drives
// both the darkness gate and the auto-brightness gain, so no separate luma pass is needed.
// Downsample an RGB565 frame into the caller-provided L8 buffer `out` (must hold at least
// (w/ds)*(h/ds) bytes) and report the downsampled dims + mean/std luma. Returns false on invalid
// dims or a null buffer. Does NOT allocate — the buffer is owned by the caller (PersonTracker's
// preview double buffer).
bool build_gray_preview(const uint8_t* rgb565, int w, int h, int ds, uint8_t* out, int* out_w, int* out_h,
                        int* out_mean_luma, int* out_std_luma, bool swap)
{
    const int ow   = w / ds;
    const int oh   = h / ds;
    *out_w         = ow;
    *out_h         = oh;
    *out_mean_luma = 0;
    *out_std_luma  = 0;
    if (ow <= 0 || oh <= 0 || out == nullptr) {
        return false;
    }
    const size_t n      = static_cast<size_t>(ow) * static_cast<size_t>(oh);
    uint8_t* gray       = out;
    const uint16_t* src = reinterpret_cast<const uint16_t*>(rgb565);
    uint32_t sum        = 0;
    uint64_t sum_sq     = 0;
    for (int oy = 0; oy < oh; ++oy) {
        const uint16_t* srow = src + static_cast<size_t>(oy * ds) * w;
        uint8_t* drow        = gray + static_cast<size_t>(oy) * ow;
        for (int ox = 0; ox < ow; ++ox) {
            uint16_t px      = rgb565_read(srow, ox * ds, swap);  // nearest sample
            int r            = ((px >> 11) & 0x1F) << 3;
            int g            = ((px >> 5) & 0x3F) << 2;
            int b            = (px & 0x1F) << 3;
            int luma         = (r * 77 + g * 150 + b * 29) >> 8;  // BT.601 luma
            drow[ox]         = static_cast<uint8_t>(luma);
            sum += static_cast<uint32_t>(luma);
            sum_sq += static_cast<uint64_t>(luma) * luma;
        }
    }
    // Mean and std-dev (flatness signal) over the downsampled set, free with the conversion.
    double m   = static_cast<double>(sum) / n;
    double var = static_cast<double>(sum_sq) / n - m * m;
    *out_mean_luma = static_cast<int>(m);
    *out_std_luma  = static_cast<int>(std::sqrt(var > 0 ? var : 0.0));
    return true;
}

// Brighten the L8 preview in place by `gain` so the on-screen mosaic matches the brightened
// frame the detector actually ran on.
void scale_gray(uint8_t* gray, size_t n, float gain)
{
    for (size_t i = 0; i < n; ++i) {
        gray[i] = static_cast<uint8_t>(std::min(255, static_cast<int>(gray[i] * gain + 0.5f)));
    }
}

// Draw a thin dim-grey bounding box (full-res coords) onto the downsampled L8 preview.
void draw_box_on_gray(uint8_t* gray, int ow, int oh, int ds, int x1, int y1, int x2, int y2)
{
    x1 = std::clamp(x1 / ds, 0, ow - 1);
    x2 = std::clamp(x2 / ds, 0, ow - 1);
    y1 = std::clamp(y1 / ds, 0, oh - 1);
    y2 = std::clamp(y2 / ds, 0, oh - 1);
    if (x2 < x1) std::swap(x1, x2);
    if (y2 < y1) std::swap(y1, y2);
    constexpr uint8_t kBoxGrey = 0x70;  // thin, dim grey box (not a prominent white frame)
    for (int x = x1; x <= x2; ++x) {    // 1px box (becomes ds px after upscale)
        gray[static_cast<size_t>(y1) * ow + x] = kBoxGrey;
        gray[static_cast<size_t>(y2) * ow + x] = kBoxGrey;
    }
    for (int y = y1; y <= y2; ++y) {
        gray[static_cast<size_t>(y) * ow + x1] = kBoxGrey;
        gray[static_cast<size_t>(y) * ow + x2] = kBoxGrey;
    }
}
}  // namespace

PersonTracker& PersonTracker::instance()
{
    static PersonTracker s;
    return s;
}

// Return the BACK buffer (the one not currently published), allocating the pair on first use.
// Reallocation only happens when a larger size is requested; since the preview dims are constant
// at runtime, that occurs exactly once (before anything is borrowed), so it never frees a buffer
// LVGL is still showing. Returns nullptr if either allocation fails (caller falls back to coarse
// luma stats and skips the preview).
uint8_t* PersonTracker::ensurePreviewBackBuffer(size_t n)
{
    if (preview_buf_size_ < n) {
        for (auto*& b : preview_buf_) {
            heap_caps_free(b);
            b = static_cast<uint8_t*>(heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        }
        if (!preview_buf_[0] || !preview_buf_[1]) {
            for (auto*& b : preview_buf_) {
                heap_caps_free(b);
                b = nullptr;
            }
            preview_buf_size_ = 0;
            return nullptr;
        }
        preview_buf_size_ = n;
    }
    return preview_buf_[preview_front_idx_ ^ 1];
}

PersonTracker::Target PersonTracker::snapshot() const
{
    Target t;
    t.seq          = seq_.load();
    t.found        = found_.load();
    t.err_x        = err_x_.load();
    t.err_y        = err_y_.load();
    t.score        = score_.load();
    t.last_seen_ms = last_seen_ms_.load();
    return t;
}

void PersonTracker::begin()
{
    bool expected = false;
    if (!started_.compare_exchange_strong(expected, true)) {
        return;  // already started
    }
    {
        Settings settings("agent", false);
        enabled_.store(settings.GetInt("face_track", 1) != 0);
        // Camera preview ON when idle. It no longer intrudes during conversations: the whole
        // person-tracker task (UHD + preview) is suspended for the duration of a conversation via
        // setActive(false) and resumed at conversation end, so the preview only ever shows while
        // the agent is idle.
        preview_enabled_.store(settings.GetInt("face_preview", 1) != 0);
    }
    ESP_LOGI(TAG, "starting detection task (enabled=%d)", (int)enabled_.load());
    // Pinned to core 1 (APP), NOT core 0. Core 0 is saturated while the agent runs —
    // WiFi (~pri 23), esp_timer (~22) and the pinned audio_input task (pri 8) all live
    // there — which stretched the ~30 ms inference wall-clock to 150-760 ms. Core 1 only
    // carries the lighter UI/motion tasks (stackchan_update pri 3, touch pri 5, imu/
    // headtouch pri 2). Priority 2 keeps person_track below stackchan_update and touch,
    // so it fills core-1 idle time without disrupting servo/LVGL smoothness.
    xTaskCreatePinnedToCore(&PersonTracker::taskTrampoline, "person_track", 8192, this, 2, &task_handle_, 1);
}

void PersonTracker::setActive(bool active)
{
    // Explicit on/off from the conversation state machine (hal_bridge::board_set_person_tracking_active,
    // called from the display SetStatus idle/conversation transition). On a false->true edge, wake the
    // task out of its paused ulTaskNotifyTake block. The notification latches, so a resume signalled
    // before the task parks is not lost.
    bool was = active_.exchange(active);
    if (active && !was && task_handle_ != nullptr) {
        xTaskNotifyGive(task_handle_);
    }
}

void PersonTracker::taskTrampoline(void* arg)
{
    static_cast<PersonTracker*>(arg)->taskLoop();
}

void PersonTracker::taskLoop()
{
    // Build the detector inside the task so model allocation happens here and
    // never blocks startXiaozhi(). ~218 KB INT8 model, embedded in flash.
    auto* detector = new uhd_detect::UltraLightweightHumanDetect(kDetectScoreThr);
    ESP_LOGI(TAG, "UHD detector ready");

    bool preview_shown = false;  // tracks whether a detection preview is currently on screen
    bool dark_mode     = false;  // when true, probe with cheap luma stats before building preview
    uint32_t last_dark_log_ms = 0;

    // Data-association state: the box we're locked onto and following.
    bool locked     = false;
    float track_cx  = 0.f;
    float track_cy  = 0.f;
    int assoc_miss  = 0;
    // Lock-confirmation debounce state: a tentative (not-yet-locked) target and how many
    // consecutive frames it has been seen near the same place.
    int lock_pending = 0;
    float pend_cx    = 0.f;
    float pend_cy    = 0.f;
    // Static-target blacklist (see rejectCurrentTarget / kBlacklistMs): a region we refuse to
    // select boxes from until bl_until_ms, set when the modifier reports the current target static.
    bool bl_active      = false;
    float bl_cx         = 0.f;
    float bl_cy         = 0.f;
    uint32_t bl_until_ms = 0;
    // Reusable UHD input buffer. Keep it small and preferably internal-RAM backed; the model was
    // trained on 64x64 stretched frames, so the detector never needs the full 320x240 RGB565 copy.
    uint16_t* det_buf = static_cast<uint16_t*>(
        heap_caps_malloc(kDetectInputSize * kDetectInputSize * sizeof(uint16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (!det_buf) {
        det_buf = static_cast<uint16_t*>(
            heap_caps_malloc(kDetectInputSize * kDetectInputSize * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    if (!det_buf) {
        ESP_LOGE(TAG, "failed to allocate UHD input buffer");
        delete detector;
        return;
    }
    int frames_since_preview = kPreviewEveryNFrames;  // detection frames since the last preview publish

    while (true) {
        // Conversation gate. When the agent is in a conversation, setActive(false) has been called;
        // stand down (drop preview, report no target so the head holds) and block until
        // setActive(true) wakes us at conversation end.
        if (!active_.load()) {
            if (preview_shown) {
                hal_bridge::board_hide_detection_preview();
                preview_shown = false;
            }
            found_.store(false);
            seq_.fetch_add(1);
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }

        if (!enabled_.load()) {
            vTaskDelay(pdMS_TO_TICKS(250));
            continue;
        }

        // Don't grab frames until the agent runtime is fully up. begin() is called
        // before Application::Initialize(), so capturing too early races audio/Display
        // init; waiting here also means tracking only runs once the agent is live.
        if (!hal_bridge::is_xiaozhi_ready()) {
            vTaskDelay(pdMS_TO_TICKS(250));
            continue;
        }

        StackChanCamera* cam = hal_bridge::board_get_camera();
        if (cam == nullptr) {
            vTaskDelay(pdMS_TO_TICKS(250));
            continue;
        }

        // While the head is modify-locked the camera belongs to someone else
        // (look_and_take_photo holds the lock across capture + review). Skip
        // grabbing frames so we neither contend for the V4L2 device nor realloc
        // the buffer that the photo path is still showing.
        if (GetStackChan().motion().isModifyLocked()) {
            vTaskDelay(pdMS_TO_TICKS(kPeriodMs));
            continue;
        }

        bool found       = false;
        float err_x      = 0.f;
        float err_y      = 0.f;
        float best_score = 0.f;
        bool candidate   = false;  // a box passed the score gate this frame (before static check)
        float cand_cx    = 0.f;
        float cand_cy    = 0.f;

        const bool want_preview = preview_enabled_.load();
        const uint32_t now_ms   = GetHAL().millis();

        // Static-target rejection from the modifier: drop the association lock and blacklist the
        // box region we were aiming at, so the stationary box stops masking other candidates and
        // isn't re-locked immediately. track_cx/cy hold the last locked target position.
        if (reject_request_.exchange(false) && locked) {
            bl_cx       = track_cx;
            bl_cy       = track_cy;
            bl_until_ms = now_ms + kBlacklistMs;
            bl_active   = true;
            locked      = false;
            lock_pending = 0;
            assoc_miss  = 0;
            ESP_LOGI(TAG, "static target rejected -> drop lock, blacklist (%.0f,%.0f) for %ums",
                     bl_cx, bl_cy, (unsigned)kBlacklistMs);
        }
        if (bl_active && now_ms >= bl_until_ms) {
            bl_active = false;
        }
        ++frames_since_preview;
        const bool want_preview_update =
            want_preview && (!preview_shown || frames_since_preview >= kPreviewEveryNFrames);
        uint8_t* preview_gray   = nullptr;
        int preview_w           = 0;
        int preview_h           = 0;
        bool scene_dark         = false;  // flat/dark frame: hide preview, restore the avatar
        // Phase-split state: the capture lambda runs while the single mmap buffer is HELD, so it
        // only samples (luma/gate/det_buf/preview) and must stay cheap. It sets frame_ready + the
        // captured frame dims; the detector->run() + association + box-draw then run BELOW, after
        // Capture() returns and the buffer has been QBUF'd (so the 141ms inference never holds it).
        bool frame_ready        = false;  // good, non-dark frame; det_buf built and ready to detect
        int cap_w               = 0;      // captured frame width  (valid after buffer freed)
        int cap_h               = 0;      // captured frame height (valid after buffer freed)
        int cap_mean_luma       = 128;    // measured frame mean luma (for the moved det log)
        int cap_luma_std        = 99;     // measured frame luma std  (for the moved det log)
        int64_t t_loop0        = esp_timer_get_time();
        int64_t t_lock_req     = 0;
        int64_t t_lock_acq     = 0;
        int64_t t_capture_done = 0;
        int64_t t_cb0          = 0;
        int64_t t_stats_done   = 0;
        int64_t t_gate_done    = 0;
        int64_t t_gain_done    = 0;
        int64_t t_detect_done  = 0;

        {
            // In active/idle tracking, the tracker is the camera owner: LLM photo tool calls run
            // during conversation mode, where active_ is false and the tracker is blocked.
            // Avoid taking the camera mutex on the hot UHD path.
            t_lock_req = esp_timer_get_time();
            t_lock_acq = t_lock_req;
            // The handler runs WHILE the single mmap buffer is HELD (req.count==1), so it stays
            // cheap (~10 ms): sample luma, run the flat/dark gate, and build the 64x64 det_buf.
            // It does NOT call detector->run() — the ~141 ms inference happens BELOW, after Capture()
            // returns and the buffer has been QBUF'd. `data` is raw RGB565-family bytes; `swap_bytes`
            // says whether to read each pixel big-endian (bit-identical to the old post-byteswap LE
            // frame). det_buf (internal RAM) and preview_gray (PSRAM) are caller-owned and survive
            // the QBUF, so detecting/drawing on them after release is safe.
            bool capture_ok = cam->Capture([&](const uint8_t* data, int w, int h, int /*fmt*/, bool swap_bytes) {
                t_cb0 = esp_timer_get_time();
                if (!data || w <= 0 || h <= 0) {
                    return;
                }
                // 1) Measure luma/std. In normal preview mode, the grayscale preview conversion
                //    gives us stats for free only on throttled preview frames. Other frames use
                //    cheap coarse stats so LVGL is not fed a new image every detector iteration.
                int mean_luma = 128;
                int luma_std  = 99;
                if (!dark_mode && want_preview_update) {
                    const size_t pn   = static_cast<size_t>(w / kPreviewDownsample) * (h / kPreviewDownsample);
                    uint8_t* back     = ensurePreviewBackBuffer(pn);
                    if (back && build_gray_preview(data, w, h, kPreviewDownsample, back, &preview_w, &preview_h,
                                                   &mean_luma, &luma_std, swap_bytes)) {
                        preview_gray = back;
                    } else {
                        frame_luma_stats(data, w, h, &mean_luma, &luma_std, swap_bytes);
                    }
                } else {
                    frame_luma_stats(data, w, h, &mean_luma, &luma_std, swap_bytes);
                }
                t_stats_done = esp_timer_get_time();

                // 2) Flatness / darkness gate: a dark or covered frame is nearly uniform (low
                //    std-dev) — the detector hallucinates a fixed "default" box on it (GC0308's
                //    black level is ~25, so mean luma alone can't tell). A real scene has
                //    structure (high std-dev). Skip detection on a featureless frame.
                if (luma_std < kFlatStd || mean_luma < kDarkLuma) {
                    uint32_t now = GetHAL().millis();
                    if (!dark_mode || now - last_dark_log_ms >= kDarkLogIntervalMs) {
                        ESP_LOGI(TAG, "scene flat/dark (luma=%d std=%d) -> skip detection", mean_luma, luma_std);
                        last_dark_log_ms = now;
                    }
                    // The camera mosaic is a pointless (and wasteful to render) flat dark frame —
                    // drop the preview and let the normal avatar come back. The back buffer we built
                    // into is persistent (double buffer) and simply left unpublished; nothing to free.
                    preview_gray = nullptr;
                    scene_dark = true;
                    dark_mode = true;
                    t_gate_done = esp_timer_get_time();
                    return;  // candidate stays false -> reported as "no person"
                }
                if (dark_mode) {
                    ESP_LOGI(TAG, "scene recovered (luma=%d std=%d) -> resume detection", mean_luma, luma_std);
                    dark_mode = false;
                    if (want_preview_update) {
                        const size_t pn = static_cast<size_t>(w / kPreviewDownsample) * (h / kPreviewDownsample);
                        uint8_t* back   = ensurePreviewBackBuffer(pn);
                        if (back && build_gray_preview(data, w, h, kPreviewDownsample, back, &preview_w, &preview_h,
                                                       &mean_luma, &luma_std, swap_bytes)) {
                            preview_gray = back;
                        } else {
                            frame_luma_stats(data, w, h, &mean_luma, &luma_std, swap_bytes);
                        }
                    }
                }
                t_gate_done = esp_timer_get_time();

                // 3) Build the detector's native 64x64 input. If the frame is dark (backlit /
                //    looking up at the user), apply gain during this resize instead of making a
                //    full 320x240 brightened copy.
                float gain = 1.0f;
                if (mean_luma < kTargetLuma) {
                    gain = std::min(kMaxGain, static_cast<float>(kTargetLuma) / static_cast<float>(mean_luma));
                }
                build_detector_input_rgb565(data, w, h, det_buf, kDetectInputSize, gain, swap_bytes);
                if (gain > 1.0f && preview_gray) {
                    scale_gray(preview_gray, static_cast<size_t>(preview_w) * preview_h, gain);
                }
                t_gain_done = esp_timer_get_time();

                // Export to taskLoop scope: the frame is good and non-dark, det_buf is built, and
                // the dims are needed below (after the buffer is freed) to scale detector boxes back
                // to camera coords. The detector->run()+association+box-draw run AFTER Capture()
                // returns, so the mmap buffer is no longer held during inference.
                cap_w         = w;
                cap_h         = h;
                cap_mean_luma = mean_luma;
                cap_luma_std  = luma_std;
                frame_ready   = true;
            });
            t_capture_done = esp_timer_get_time();
            if (!capture_ok) {
                ESP_LOGW(TAG, "[PERF] capture failed lock_wait=%.2f capture=%.2f",
                         (t_lock_acq - t_lock_req) / 1000.0f,
                         (t_capture_done - t_lock_acq) / 1000.0f);
            }
        }
        // ---- mmap buffer is now QBUF'd (released) -- the ~141 ms inference below no longer holds it ----

        // 4+5) Inference + data association + accept/lock/debounce + box-draw. Identical logic to
        //      the old in-lambda code; only its LOCATION moved here (after Capture() returns) so the
        //      single DVP mmap buffer is freed before the slow detector->run(). det_buf/preview_gray
        //      survive the QBUF. cap_w/cap_h replace the lambda's w/h.
        if (frame_ready && !scene_dark) {
            const int w = cap_w;
            const int h = cap_h;
            const float det_to_frame_x = static_cast<float>(w) / static_cast<float>(kDetectInputSize);
            const float det_to_frame_y = static_cast<float>(h) / static_cast<float>(kDetectInputSize);
            auto sx_box = [&](int x) {
                return std::clamp(static_cast<int>(std::lround(x * det_to_frame_x)), 0, w - 1);
            };
            auto sy_box = [&](int y) {
                return std::clamp(static_cast<int>(std::lround(y * det_to_frame_y)), 0, h - 1);
            };
            auto load_scaled_box = [&](const dl::detect::result_t& r, int& x1, int& y1, int& x2, int& y2) {
                x1 = sx_box(r.box[0]);
                y1 = sy_box(r.box[1]);
                x2 = sx_box(r.box[2]);
                y2 = sy_box(r.box[3]);
                if (x2 < x1) {
                    std::swap(x1, x2);
                }
                if (y2 < y1) {
                    std::swap(y1, y2);
                }
            };
            // Reject boxes sitting on a blacklisted static target (see kBlacklistMs). Applied in
            // BOTH selection branches so the furniture is neither re-followed (locked) nor
            // re-selected as the largest box (unlocked) while the blacklist is active.
            auto in_blacklist = [&](float cx, float cy) {
                if (!bl_active) return false;
                float d2 = (cx - bl_cx) * (cx - bl_cx) + (cy - bl_cy) * (cy - bl_cy);
                return d2 < kBlacklistRadiusPx * kBlacklistRadiusPx;
            };

            // Detect on the native-size frame and scale boxes back to camera coords. det_buf already
            // holds the gain-applied LE 64x64 input, so the model input is unchanged.
            dl::image::img_t img;
            img.data     = reinterpret_cast<uint8_t*>(det_buf);
            img.width    = kDetectInputSize;
            img.height   = kDetectInputSize;
            img.pix_type = dl::image::DL_IMAGE_PIX_TYPE_RGB565LE;
            int bx1 = 0, by1 = 0, bx2 = 0, by2 = 0;
            float pscore  = 0.f;
            bool have_box = false;
            auto& results = detector->run(img);

            // Pick ONE box via data association. Locked: the box whose HEAD point is nearest
            // the tracked target (within the gate) — follow the same person, ignore FP boxes
            // elsewhere. Unlocked: lock onto the largest box (closest/most prominent ~ the
            // person). The aim point is biased toward the top of the box (kAimHeadFrac) so we
            // track the head/face, not the chest — vital up close where the box fills frame.
            if (locked) {
                float best_d2 = kAssocGatePx * kAssocGatePx;
                for (const auto& r : results) {
                    if (r.box.size() < 4 || r.score < kAimScoreThr) continue;
                    int rx1, ry1, rx2, ry2;
                    load_scaled_box(r, rx1, ry1, rx2, ry2);
                    float cx = 0.5f * (rx1 + rx2);
                    float cy = ry1 + kAimHeadFrac * (ry2 - ry1);
                    if (in_blacklist(cx, cy)) continue;
                    float d2 = (cx - track_cx) * (cx - track_cx) + (cy - track_cy) * (cy - track_cy);
                    if (d2 <= best_d2) {
                        best_d2  = d2;
                        bx1 = rx1; by1 = ry1; bx2 = rx2; by2 = ry2;
                        pscore = r.score; have_box = true;
                    }
                }
            } else {
                int best_area = -1;
                for (const auto& r : results) {
                    if (r.box.size() < 4 || r.score < kAimScoreThr) continue;
                    int rx1, ry1, rx2, ry2;
                    load_scaled_box(r, rx1, ry1, rx2, ry2);
                    float cx = 0.5f * (rx1 + rx2);
                    float cy = ry1 + kAimHeadFrac * (ry2 - ry1);
                    if (in_blacklist(cx, cy)) continue;
                    int a = (rx2 - rx1) * (ry2 - ry1);
                    if (a > best_area) {
                        best_area = a;
                        bx1 = rx1; by1 = ry1; bx2 = rx2; by2 = ry2;
                        pscore = r.score; have_box = true;
                    }
                }
            }

            bool accept = false;
            if (have_box) {
                float hx = 0.5f * (bx1 + bx2);
                float hy = by1 + kAimHeadFrac * (by2 - by1);  // head/face point, not body center
                if (locked) {
                    accept = true;  // already tracking; the box was gated by association above
                } else {
                    // Not locked yet: confirm over consecutive consistent frames before
                    // committing (debounces transient noise FPs that jump frame-to-frame).
                    float pd2 = (hx - pend_cx) * (hx - pend_cx) + (hy - pend_cy) * (hy - pend_cy);
                    if (lock_pending > 0 && pd2 <= kAssocGatePx * kAssocGatePx) {
                        ++lock_pending;
                    } else {
                        lock_pending = 1;
                    }
                    pend_cx = hx;
                    pend_cy = hy;
                    if (lock_pending >= kConfirmHits) {
                        locked = true;
                        accept = true;
                    }
                }
                if (accept) {
                    cand_cx    = hx;
                    cand_cy    = hy;
                    err_x      = hx / static_cast<float>(w) - 0.5f;
                    err_y      = hy / static_cast<float>(h) - 0.5f;
                    best_score = pscore;
                    candidate  = true;
                    track_cx   = hx;
                    track_cy   = hy;
                    assoc_miss = 0;
                }
            } else {
                // No box this frame. Reset the tentative confirmation; if we were locked,
                // coast and drop the lock only after a sustained miss.
                lock_pending = 0;
                if (locked && ++assoc_miss > kReacquireMissDet) {
                    locked = false;
                }
            }
            ESP_LOGI(TAG, "det n=%d luma=%d std=%d locked=%d pend=%d miss=%d score=%.2f box=[%d,%d,%d,%d] -> %s",
                     (int)results.size(), cap_mean_luma, cap_luma_std, (int)locked, lock_pending, assoc_miss, pscore,
                     bx1, by1, bx2, by2, candidate ? "DET" : "none");

            // Draw the tracked box onto the preview mosaic only once the target is confirmed
            // (candidate) — never for an unconfirmed/transient box.
            if (preview_gray && candidate) {
                draw_box_on_gray(preview_gray, preview_w, preview_h, kPreviewDownsample, bx1, by1, bx2, by2);
            }
            t_detect_done = esp_timer_get_time();
        }

        // The tracker reports whether the associated target was detected this frame. Static-
        // target rejection lives in PersonTrackModifier (it knows the control state).
        found = candidate;

        // Preview (LVGL has its own lock).
        if (scene_dark) {
            // Flat/dark scene: the camera mosaic is useless and wasteful to render — hide the
            // preview so the normal full-screen avatar comes back.
            if (preview_shown) {
                hal_bridge::board_hide_detection_preview();
                preview_shown = false;
            }
        } else if (preview_gray) {
            // Camera mosaic + tracked box. face_overlay = engaged: when locked, the real avatar
            // face is composited (cropped) over the camera; otherwise the plain mosaic shows.
            // preview_gray is the back buffer; publishing it (borrowed) makes it the new front, so
            // flip the index — the next frame writes the other buffer, never the one LVGL now shows.
            // Best-effort: if LVGL is busy the publish is skipped (returns false); keep BOTH buffers
            // (no flip) and do NOT reset the frame counter, so the next eligible frame retries.
            // Detection is never blocked on the lock.
            if (hal_bridge::board_try_show_detection_preview(preview_gray, preview_w, preview_h,
                                                             engaged_.load(), kPreviewLockTimeoutMs)) {
                preview_front_idx_ ^= 1;
                preview_shown = true;
                frames_since_preview = 0;
            }
        } else if (preview_shown && !want_preview) {
            hal_bridge::board_hide_detection_preview();
            preview_shown = false;
        }
        int64_t t_preview_done = esp_timer_get_time();

        ESP_LOGI(TAG,
                 "[PERF] tracker lock_wait=%.2f capture_total=%.2f cb_delay=%.2f stats=%.2f gate=%.2f gain=%.2f "
                 "detect_assoc=%.2f preview_submit=%.2f loop=%.2f preview=%d dark=%d found=%d",
                 (t_lock_acq - t_lock_req) / 1000.0f,
                 (t_capture_done - t_lock_acq) / 1000.0f,
                 (t_cb0 > 0 ? t_cb0 - t_lock_acq : 0) / 1000.0f,
                 (t_stats_done > 0 && t_cb0 > 0 ? t_stats_done - t_cb0 : 0) / 1000.0f,
                 (t_gate_done > 0 && t_stats_done > 0 ? t_gate_done - t_stats_done : 0) / 1000.0f,
                 (t_gain_done > 0 && t_gate_done > 0 ? t_gain_done - t_gate_done : 0) / 1000.0f,
                 (t_detect_done > 0 && t_gain_done > 0 ? t_detect_done - t_gain_done : 0) / 1000.0f,
                 (t_preview_done - t_capture_done) / 1000.0f,
                 (t_preview_done - t_loop0) / 1000.0f,
                 (int)want_preview,
                 (int)scene_dark,
                 (int)found);

        if (found) {
            err_x_.store(err_x);
            err_y_.store(err_y);
            score_.store(best_score);
            last_seen_ms_.store(GetHAL().millis());
            found_.store(true);
        } else {
            found_.store(false);
        }
        seq_.fetch_add(1);

        vTaskDelay(pdMS_TO_TICKS(kPeriodMs));
    }
}

}  // namespace stackchan::vision
