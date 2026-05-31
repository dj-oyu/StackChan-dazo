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
constexpr uint32_t kPeriodMs = 120;  // ~8 Hz detection cadence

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

// Mean + std-dev of luma over a coarse subsample of an RGB565-LE frame (cheap; the
// darkness/flatness signal when the preview is off so build_gray_preview doesn't run).
void frame_luma_stats(const uint8_t* rgb565, int w, int h, int* out_mean, int* out_std)
{
    const uint16_t* src = reinterpret_cast<const uint16_t*>(rgb565);
    constexpr int step  = 16;  // ~1/256 of pixels
    uint32_t sum        = 0;
    uint64_t sum_sq     = 0;
    int cnt             = 0;
    for (int y = 0; y < h; y += step) {
        const uint16_t* row = src + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; x += step) {
            uint16_t px = row[x];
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

// Brighten an RGB565-LE frame by `gain` (>=1) into dst (same layout), saturating per channel.
void apply_gain_rgb565(const uint8_t* src_b, uint8_t* dst_b, size_t n_px, float gain)
{
    const uint16_t* src = reinterpret_cast<const uint16_t*>(src_b);
    uint16_t* dst       = reinterpret_cast<uint16_t*>(dst_b);
    for (size_t i = 0; i < n_px; ++i) {
        uint16_t px = src[i];
        int r       = std::min(31, static_cast<int>(((px >> 11) & 0x1F) * gain + 0.5f));
        int g       = std::min(63, static_cast<int>(((px >> 5) & 0x3F) * gain + 0.5f));
        int b       = std::min(31, static_cast<int>((px & 0x1F) * gain + 0.5f));
        dst[i]      = static_cast<uint16_t>((r << 11) | (g << 5) | b);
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
// Caller (board_show_detection_preview) takes ownership of the buffer. nullptr on alloc fail.
uint8_t* build_gray_preview(const uint8_t* rgb565, int w, int h, int ds, int* out_w, int* out_h, int* out_mean_luma,
                            int* out_std_luma)
{
    const int ow   = w / ds;
    const int oh   = h / ds;
    *out_w         = ow;
    *out_h         = oh;
    *out_mean_luma = 0;
    *out_std_luma  = 0;
    if (ow <= 0 || oh <= 0) {
        return nullptr;
    }
    const size_t n = static_cast<size_t>(ow) * static_cast<size_t>(oh);
    auto* gray     = static_cast<uint8_t*>(heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!gray) {
        return nullptr;
    }
    const uint16_t* src = reinterpret_cast<const uint16_t*>(rgb565);
    uint32_t sum        = 0;
    uint64_t sum_sq     = 0;
    for (int oy = 0; oy < oh; ++oy) {
        const uint16_t* srow = src + static_cast<size_t>(oy * ds) * w;
        uint8_t* drow        = gray + static_cast<size_t>(oy) * ow;
        for (int ox = 0; ox < ow; ++ox) {
            uint16_t px      = srow[ox * ds];  // nearest sample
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
    return gray;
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
        preview_enabled_.store(settings.GetInt("face_preview", 1) != 0);
    }
    ESP_LOGI(TAG, "starting detection task (enabled=%d)", (int)enabled_.load());
    // Pinned to core 1 (APP), NOT core 0. Core 0 is saturated while the agent runs —
    // WiFi (~pri 23), esp_timer (~22) and the pinned audio_input task (pri 8) all live
    // there — which stretched the ~30 ms inference wall-clock to 150-760 ms. Core 1 only
    // carries the lighter UI/motion tasks (stackchan_update pri 3, touch pri 5, imu/
    // headtouch pri 2). Priority 2 keeps person_track below stackchan_update and touch,
    // so it fills core-1 idle time without disrupting servo/LVGL smoothness.
    xTaskCreatePinnedToCore(&PersonTracker::taskTrampoline, "person_track", 8192, this, 2, nullptr, 1);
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
    // Reusable brightened-frame buffer for auto-brightness (RGB565, sized lazily to the frame;
    // never freed — the task runs for the lifetime of the process).
    uint16_t* enh = nullptr;
    size_t enh_px = 0;

    while (true) {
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
        uint8_t* preview_gray   = nullptr;
        int preview_w           = 0;
        int preview_h           = 0;
        bool scene_dark         = false;  // flat/dark frame: hide preview, restore the avatar

        {
            // Serialize with the photo/vision path (look_and_take_photo also calls
            // Capture()); a single V4L2 device cannot be dequeued from two tasks. The
            // handler runs while frame_ is valid; we do detection + preview build there.
            std::lock_guard<std::mutex> lk(hal_bridge::camera_capture_mutex());
            cam->Capture([&](const uint8_t* data, int w, int h, int fmt) {
                if (!data || w <= 0 || h <= 0 || fmt != V4L2_PIX_FMT_RGB565) {
                    return;
                }
                const size_t npx = static_cast<size_t>(w) * static_cast<size_t>(h);

                // 1) Measure luma/std. In normal preview mode, the grayscale preview conversion
                //    gives us stats for free. While already in a flat/dark scene, probe with the
                //    cheap stats pass first; if it is still dark, avoid allocating/rendering a
                //    useless L8 preview buffer.
                int mean_luma = 128;
                int luma_std  = 99;
                if (dark_mode || !want_preview) {
                    frame_luma_stats(data, w, h, &mean_luma, &luma_std);
                } else {
                    preview_gray = build_gray_preview(data, w, h, kPreviewDownsample, &preview_w, &preview_h,
                                                      &mean_luma, &luma_std);
                    if (preview_gray == nullptr) {
                        frame_luma_stats(data, w, h, &mean_luma, &luma_std);
                    }
                }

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
                    // drop the preview and let the normal avatar come back. Free the buffer we
                    // built only to measure luma; it is never shown.
                    if (preview_gray) {
                        heap_caps_free(preview_gray);
                        preview_gray = nullptr;
                    }
                    scene_dark = true;
                    dark_mode = true;
                    return;  // candidate stays false -> reported as "no person"
                }
                if (dark_mode) {
                    ESP_LOGI(TAG, "scene recovered (luma=%d std=%d) -> resume detection", mean_luma, luma_std);
                    dark_mode = false;
                    if (want_preview) {
                        preview_gray = build_gray_preview(data, w, h, kPreviewDownsample, &preview_w, &preview_h,
                                                          &mean_luma, &luma_std);
                        if (preview_gray == nullptr) {
                            frame_luma_stats(data, w, h, &mean_luma, &luma_std);
                        }
                    }
                }

                // 3) Auto-brightness: if the frame is dark (backlit / looking up at the user),
                //    brighten a copy toward kTargetLuma and run detection on it. Brighten the
                //    preview by the same gain so the on-screen mosaic matches what we detect on.
                const uint8_t* det_src = data;
                if (mean_luma < kTargetLuma) {
                    float gain = std::min(kMaxGain, static_cast<float>(kTargetLuma) / static_cast<float>(mean_luma));
                    if (enh == nullptr || enh_px < npx) {
                        if (enh) heap_caps_free(enh);
                        enh    = static_cast<uint16_t*>(heap_caps_malloc(npx * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
                        enh_px = enh ? npx : 0;
                    }
                    if (enh) {
                        apply_gain_rgb565(data, reinterpret_cast<uint8_t*>(enh), npx, gain);
                        det_src = reinterpret_cast<const uint8_t*>(enh);
                        if (preview_gray) {
                            scale_gray(preview_gray, static_cast<size_t>(preview_w) * preview_h, gain);
                        }
                    }
                }

                // 4) Detect on the (possibly brightened) frame.
                dl::image::img_t img;
                img.data     = const_cast<uint8_t*>(det_src);
                img.width    = w;
                img.height   = h;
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
                        float cx = 0.5f * (r.box[0] + r.box[2]);
                        float cy = r.box[1] + kAimHeadFrac * (r.box[3] - r.box[1]);
                        float d2 = (cx - track_cx) * (cx - track_cx) + (cy - track_cy) * (cy - track_cy);
                        if (d2 <= best_d2) {
                            best_d2  = d2;
                            bx1 = r.box[0]; by1 = r.box[1]; bx2 = r.box[2]; by2 = r.box[3];
                            pscore = r.score; have_box = true;
                        }
                    }
                } else {
                    int best_area = -1;
                    for (const auto& r : results) {
                        if (r.box.size() < 4 || r.score < kAimScoreThr) continue;
                        int a = (r.box[2] - r.box[0]) * (r.box[3] - r.box[1]);
                        if (a > best_area) {
                            best_area = a;
                            bx1 = r.box[0]; by1 = r.box[1]; bx2 = r.box[2]; by2 = r.box[3];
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
                         (int)results.size(), mean_luma, luma_std, (int)locked, lock_pending, assoc_miss, pscore,
                         bx1, by1, bx2, by2, candidate ? "DET" : "none");

                // 5) Draw the tracked box onto the preview mosaic only once the target is
                //    confirmed (candidate) — never for an unconfirmed/transient box.
                if (preview_gray && candidate) {
                    draw_box_on_gray(preview_gray, preview_w, preview_h, kPreviewDownsample, bx1, by1, bx2, by2);
                }
            });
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
            hal_bridge::board_show_detection_preview(preview_gray, preview_w, preview_h, engaged_.load());
            preview_shown = true;
        } else if (preview_shown && !want_preview) {
            hal_bridge::board_hide_detection_preview();
            preview_shown = false;
        }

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
