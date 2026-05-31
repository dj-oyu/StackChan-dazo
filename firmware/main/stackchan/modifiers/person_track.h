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

        // After a target was judged static (a wall/furniture the head had centered and that
        // never moved), stand down for a cooldown so IdleMotion can scan the head elsewhere
        // instead of us immediately re-centering the same spot.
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
            auto cur         = motion.getCurrentAngles();  // 0.1deg units (yaw, pitch)
            accum_yaw_       = cur.x;
            accum_pitch_     = cur.y;
            active_          = true;
            centered_streak_ = 0;
            tracker.setEngaged(true);
        }

        // Only steer on a genuine NEW detection (t.found this frame, new seq). On a missed
        // frame we coast: hold the current head position and wait for the next detection,
        // rather than re-integrating a stale error.
        if (!t.found || t.seq == last_seq_) {
            return;
        }
        last_seq_ = t.seq;

        bool moved = false;
        if (std::fabs(t.err_x) > kDeadzoneX) {
            int d = static_cast<int>(std::lround(kKpYaw * t.err_x)) * kYawDir;
            d     = uitk::clamp(d, -kMaxStepYaw, kMaxStepYaw);
            accum_yaw_ = uitk::clamp(accum_yaw_ + d, kYawMin, kYawMax);
            moved      = true;
        }
        if (std::fabs(t.err_y) > kDeadzoneY) {
            int d = static_cast<int>(std::lround(kKpPitch * t.err_y)) * kPitchDir;
            d     = uitk::clamp(d, -kMaxStepPitch, kMaxStepPitch);
            accum_pitch_ = uitk::clamp(accum_pitch_ + d, kPitchMin, kPitchMax);
            moved        = true;
        }
        if (moved) {
            motion.moveWithSpeed(accum_yaw_, accum_pitch_, kSpeed);
            centered_streak_ = 0;  // target needed correcting -> it's moving -> not static
        } else {
            // Target sits inside the deadzone (centered, not moving). A real person fidgets
            // and leaves the deadzone; a wall/furniture stays put. After enough consecutive
            // still detections, judge it static: stand down + cooldown so idle scans away.
            // (This uses the controller's own "no correction needed" state — no servo read,
            // and it works *while* aiming, unlike an isMoving()/box-stillness check.)
            if (++centered_streak_ >= kStaticHoldHits) {
                ignore_until_ms_ = now + kStaticCooldownMs;
                disengage(tracker);
            }
        }
    }

private:
    void disengage(vision::PersonTracker& tracker)
    {
        if (active_) {
            active_ = false;
            tracker.setEngaged(false);
        }
        centered_streak_ = 0;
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
    // Static-target rejection: this many consecutive centered (deadzone) detections marks the
    // target static, then we stand down for the cooldown so idle motion looks elsewhere.
    static constexpr int kStaticHoldHits        = 16;    // ~2 s at the ~8 Hz detect rate
    static constexpr uint32_t kStaticCooldownMs = 5000;

    bool active_              = false;
    uint32_t last_seq_        = 0;
    int accum_yaw_            = 0;
    int accum_pitch_          = 0;
    int centered_streak_      = 0;
    uint32_t ignore_until_ms_ = 0;
};

}  // namespace stackchan
