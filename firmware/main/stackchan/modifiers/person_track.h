/*
 * SPDX-FileCopyrightText: 2026 dj-oyu
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include "../modifiable.h"
#include "../vision/person_tracker.h"
#include <smooth_ui_toolkit.hpp>
#include <uitk/short_namespace.hpp>
#include <hal/hal.h>
#include <esp_log.h>
#include <cmath>

namespace stackchan {

/**
 * @brief Aims the head toward a detected person.
 *
 * Runs on the avatar/servo update thread and consumes PersonTracker's published
 * offset. This is a proportional visual-servo controller: each new detection
 * nudges the *current* head angle toward the person by an amount proportional to
 * how far off-center they are. (Mapping image position directly to an absolute
 * head angle would be wrong — as the head turns and the person re-centers, the
 * command must converge to "no further movement", which only incremental control
 * gives you.)
 *
 * Arbitration: when engaged it sets PersonTracker::setEngaged(true) so
 * IdleMotionModifier stands down, and it yields entirely while the motion is
 * modify-locked (e.g. during look_and_take_photo).
 */
class PersonTrackModifier : public Modifier {
public:
    void _update(Modifiable& stackchan) override
    {
        auto& tracker = vision::PersonTracker::instance();
        auto& motion  = stackchan.motion();

        uint32_t now = GetHAL().millis();

        if (!stackchan.hasAvatar() || !tracker.enabled() || motion.isModifyLocked()) {
            disengage(tracker);
            return;
        }

        // After a target was judged static, stand down briefly. This is only a short *bridge*:
        // the real suppression is the tracker's spatial blacklist (rejectCurrentTarget below),
        // which keeps the same furniture box from being re-locked while still allowing OTHER
        // candidates. The bridge just covers the one-loop latency until the tracker applies it,
        // so we don't re-engage the stale furniture detection in the meantime.
        if (now < ignore_until_ms_) {
            disengage(tracker);
            return;
        }

        auto t = tracker.snapshot();
        // Coast through detection dropouts: stay engaged as long as a person was seen within
        // kLostTimeoutMs, even if THIS frame missed. The weak model only detects intermittently
        // (distance/angle), so disengaging on a single miss makes tracking flicker and fail.
        bool fresh = (now - t.last_seen_ms < kLostTimeoutMs);
        if (!fresh) {
            disengage(tracker);
            return;
        }

        // Rising edge: seed the integrator from where the head currently points so
        // we drive relative to reality, then claim engagement to mute idle motion.
        if (!active_) {
            auto cur     = motion.getCurrentAngles();  // 0.1deg units (yaw, pitch)
            accum_yaw_   = cur.x;
            accum_pitch_ = cur.y;
            active_         = true;
            stuck_since_ms_ = 0;  // reset the "railed and can't aim" dwell timer
            tracker.setEngaged(true);
        }

        // Only steer on a genuine NEW detection (t.found this frame, new seq). On a missed
        // frame we coast: hold the current head position and wait for the next detection,
        // rather than re-integrating a stale error.
        if (!t.found || t.seq == last_seq_) {
            return;
        }
        last_seq_ = t.seq;

        const int prev_yaw   = accum_yaw_;
        const int prev_pitch = accum_pitch_;
        bool want_move       = false;  // a correction was requested (target outside the deadzone)
        if (std::fabs(t.err_x) > kDeadzoneX) {
            int d = static_cast<int>(std::lround(kKpYaw * t.err_x)) * kYawDir;
            d     = uitk::clamp(d, -kMaxStepYaw, kMaxStepYaw);
            accum_yaw_ = uitk::clamp(accum_yaw_ + d, kYawMin, kYawMax);
            want_move  = true;
        }
        if (std::fabs(t.err_y) > kDeadzoneY) {
            int d = static_cast<int>(std::lround(kKpPitch * t.err_y)) * kPitchDir;
            d     = uitk::clamp(d, -kMaxStepPitch, kMaxStepPitch);
            accum_pitch_ = uitk::clamp(accum_pitch_ + d, kPitchMin, kPitchMax);
            want_move    = true;
        }
        // Did the head pose actually change? A correction the clamp swallowed (head already at its
        // yaw/pitch limit) leaves accum unchanged.
        const bool head_changed = (accum_yaw_ != prev_yaw) || (accum_pitch_ != prev_pitch);
        if (head_changed) {
            motion.moveWithSpeed(accum_yaw_, accum_pitch_, kSpeed);
        }

        // Give-up condition: NOT "the target stopped moving" (that would abandon a still / inactive
        // PERSON we are looking straight at), but "we are trying to aim and physically CAN'T". That
        // is exactly want_move (target outside the deadzone, we asked to turn) AND !head_changed (the
        // servo is railed at a limit, the command didn't budge). A target we can actually center
        // clears want_move, so a motionless person stays tracked indefinitely; only an unreachable
        // box — furniture off to the side at the yaw/pitch clamp, the observed permanent-lock case —
        // trips this. Sustained for kStuckHoldMs, we drop the tracker lock + blacklist the spot.
        const bool stuck = want_move && !head_changed;
        if (stuck) {
            if (stuck_since_ms_ == 0) {
                stuck_since_ms_ = now;
            } else if (now - stuck_since_ms_ >= kStuckHoldMs) {
                ESP_LOGI("PersonTrk", "unreachable target -> reject (stuck %ums, err=%.2f,%.2f accum=%d,%d)",
                         (unsigned)(now - stuck_since_ms_), t.err_x, t.err_y, accum_yaw_, accum_pitch_);
                tracker.rejectCurrentTarget();
                ignore_until_ms_ = now + kRejectBridgeMs;
                disengage(tracker);
                return;
            }
        } else {
            stuck_since_ms_ = 0;  // centered (no correction wanted) or still free to move -> not stuck
        }

        if (now - dbg_log_ms_ >= kDbgLogMs) {
            dbg_log_ms_ = now;
            ESP_LOGI("PersonTrk", "engaged err=%.2f,%.2f accum=%d,%d want=%d moved=%d stuck=%ums",
                     t.err_x, t.err_y, accum_yaw_, accum_pitch_, (int)want_move, (int)head_changed,
                     (unsigned)(stuck ? now - stuck_since_ms_ : 0));
        }
    }

private:
    void disengage(vision::PersonTracker& tracker)
    {
        if (active_) {
            active_ = false;
            tracker.setEngaged(false);
        }
    }

    // ---- Tunables. Signs/gains assume the GC0308 mounting + servo polarity and
    //      MUST be confirmed on device (see build/verify step). ----
    static constexpr uint32_t kLostTimeoutMs = 3000;  // coast/hold this long after the last detection
    static constexpr int kYawDir   = +1;  // flip if the head turns AWAY from the person
    static constexpr int kPitchDir = +1;  // flip if the head tilts the wrong way
    static constexpr float kKpYaw   = 700.f;  // err_x 0.5 -> ~350 (0.1deg) = ~35deg toward person
    static constexpr float kKpPitch = 220.f;  // intentionally gentle: "yaw main, pitch mild"
    static constexpr int kMaxStepYaw   = 260;
    static constexpr int kMaxStepPitch = 90;
    static constexpr float kDeadzoneX = 0.08f;
    static constexpr float kDeadzoneY = 0.14f;  // wider -> less vertical fidget
    static constexpr int kYawMin = -800, kYawMax = 800;
    static constexpr int kPitchMin = 100, kPitchMax = 500;
    static constexpr int kSpeed = 260;
    // Give-up on an UNREACHABLE target (see _update): when a correction is requested but the servo
    // is railed (head can't move toward the target) continuously for kStuckHoldMs, drop the lock +
    // blacklist the spot. This deliberately does NOT fire on a centered still target, so an inactive
    // person we are looking straight at is kept. kRejectBridgeMs is the short local stand-down that
    // covers the tracker's one-loop latency before its spatial blacklist takes over.
    static constexpr uint32_t kStuckHoldMs    = 2000;
    static constexpr uint32_t kRejectBridgeMs = 1000;
    static constexpr uint32_t kDbgLogMs       = 700;  // throttle for the engaged-state debug log

    bool active_              = false;
    uint32_t last_seq_        = 0;
    int accum_yaw_            = 0;
    int accum_pitch_          = 0;
    // "Railed and can't aim" dwell: millis() when the stall began, 0 when not stalled.
    uint32_t stuck_since_ms_  = 0;
    uint32_t ignore_until_ms_ = 0;
    uint32_t dbg_log_ms_      = 0;
};

}  // namespace stackchan
