# Handover — Stack-chan person tracking

Last updated: 2026-06-01. Branch `main`, pushed to **origin (dj-oyu) only** — never push/PR to
upstream (m5stack); its push URL is disabled.

Deep technical detail lives in Claude memory `person-tracking-uhd.md`. This file is the
session-level "where we are / what's next".

## What shipped this session

Commit `e74f1b7` `feat(firmware): person tracking — head turns toward people in agent mode`
(pushed to origin/main). Stack-chan detects a person and turns its head toward them while the
AI agent app is open.

- **Detector**: PINTO0309 UHD ultra-lightweight human model (w16, 64×64 INT8) via esp-dl,
  TIE728-accelerated (~23–30 ms). Component `components/uhd_detect/`.
- **Task**: `main/stackchan/vision/person_tracker.{h,cpp}` — core-1, ~8 Hz: capture → detect →
  publish offset (atomics). Uses `StackChanCamera::Capture(forward)` (no shutter/preview).
- **Aim**: `main/stackchan/modifiers/person_track.h` — incremental P-control, yaw main / pitch
  gentle. Aim point biased to the **head** (`kAimHeadFrac`=0.25, top of box) so it looks up at
  the face up close.
- **Lock indicator**: live avatar face **cropped to a 220×150 box and composited over the camera
  preview** (PiP), native size, all stock eyelid expressions intact
  (`StackChanAvatarDisplay::SetFaceOverlay`).
- **Robustness** (the model's score is effectively BINARY — can't rank by score; FP rejection is
  geometric/temporal):
  - **Flatness (luma std-dev) gate** — the real darkness detector. GC0308 black level is ~25 so a
    mean-luma gate is useless; a flat/dark field makes the model emit a *stable* score-0.50
    phantom box (debounce can't kill it). `std < kFlatStd`(10) → skip + **hide preview, restore
    full avatar**. Measured dark std 0–2, lit scene 15–33.
  - **Auto-brightness** — `luma < kTargetLuma`(110) → brighten a copy by `gain≤kMaxGain`(3) and
    detect+preview on it (backlit / looking-up faces).
  - **Lock-confirmation debounce** (`kConfirmHits`=3) for transient FPs; **coast** through
    dropouts (`kReacquireMissDet`=25, `kLostTimeoutMs`=3000); **static-target rejection** stands
    down on walls/furniture.
- Plumbing: `TIE728_BOOST`, OTA partitions grown, non-fatal I2C reads, camera capture mutex.

Validated live via direct COM3 serial capture: dark → `scene flat/dark … -> skip` + avatar
returns; lit person → `pend=1→2→3 locked -> DET`.

## Open issues / next steps

1. **P0: face-overlay flicker while locked**. With `face_overlay=true`, the Stack-chan face
   flickers at high frequency; visually it looks like the face is being reprinted from the top
   scanline downward. This is different from the dark/light preview toggle below. Likely area to
   inspect first:
   - `PersonTracker::taskLoop()` calls `board_show_detection_preview()` every detection frame,
     which does `SetPreviewImage()` and then `SetFaceOverlay()`.
   - `SetPreviewImage()` moves the full-screen preview to foreground; `SetFaceOverlay(true)` then
     resizes/moves the avatar panel back above it.
   - At the same time `_stackchan_update_task` updates the avatar at ~50 Hz, and beat-reactive mode
     may also move eye/mouth LVGL objects. The draw order/invalidated regions may be racing or
     forcing partial top-to-bottom SPI flushes.
   Candidate fixes: make overlay state idempotent and only change z-order/size when the mode
   changes; keep the preview permanently behind the avatar panel while locked; avoid resizing the
   avatar panel every preview frame; consider a single display-compositor state machine instead of
   separate preview + overlay calls.
   - 2026-06-01 partial fix in working tree: `StackChanAvatarDisplay::SetDetectionPreviewImage()`
     now updates the preview image and overlay state under one LVGL lock. Overlay size/z-order is
     idempotent (`face_overlay_active_`) and only changes on mode transitions, so beat effects can
     keep moving the eyes/mouth without UHD repeatedly reordering/resizing the panel each frame.
     On-device check: this removed the high-frequency locked-face flicker.
2. **P0: arbitrate avatar display ownership across normal / UHD tracking / beat-detect modes**.
   Right now normal avatar animation, UHD person-tracking preview+face overlay, and beat-reactive
   face motion all mutate the same LVGL avatar objects independently. Define explicit display
   modes and priority, for example:
   - Normal avatar: full-screen avatar owns face/expressions; no camera preview.
   - UHD searching: camera mosaic may own the background; avatar should either be hidden or left
     full-screen behind the preview, but not repeatedly reordered.
   - UHD locked: camera preview background + stable cropped face overlay; beat headbang/expression
     changes remain active and must be composed with the cropped face, not disabled.
   - Beat detect: owns LEDs and face/headbang offsets as an entertainment layer; it should not
     mutate preview z-order or avatar panel size.
   The practical task is to centralize this arbitration near `StackChanAvatarDisplay`/`hal_bridge`
   so individual subsystems request a mode instead of directly fighting z-order, object size, and
   face positions.
3. **P0/P1: frame-budget and task-priority cleanup after adding per-frame heavy work**. UHD
   inference, grayscale preview construction, gain copy, LVGL image replacement, and avatar update
   now run regularly while the agent is active. Current intent is documented in comments
   (`person_track` priority 2 on core 1; `stackchan` update and LVGL port priority 3), but it still
   needs measurement and optimization. Add instrumentation for:
   - capture, preview build, gain copy, inference, display update, and LVGL flush durations
   - core-1 runtime share for `person_track`, `stackchan`, LVGL, touch, and servo/IMU-related tasks
   - heap/PSRAM allocation churn from replacing `LvglImage` every detection frame
   Then reduce work where possible: reuse preview image descriptors/buffers, rate-limit display
   refresh separately from detection, skip `SetFaceOverlay()` unless the overlay state changes, and
   keep expensive preview rendering disabled or lower-rate when not needed for debugging.
4. **UNVERIFIED: head-aim direction signs** (`person_track.h` `kYawDir`/`kPitchDir`, both +1).
   Need to confirm on-device the head turns *toward* the person/face, not away. If it looks the
   wrong way up close, flip the offending sign. This is the top thing to check.
5. **Detection rate is intermittent** (weak binary model — frequent `n=0` even on a present
   person; coast + auto-brightness paper over it). If still poor at desk distance, candidate
   levers (not yet tried): real sensor exposure/gain control via V4L2 on the GC0308 (no API
   exposed yet — `stackchan_camera` has no exposure setter), or multi-crop detection.
6. **Possible preview toggle flicker at the dark/light boundary** (std ≈ kFlatStd=10). If preview
   toggles on/off near that edge, add hysteresis (separate enter/exit thresholds) to the flatness
   gate and/or a short debounce window before hiding/showing the preview background. This is
   separate from the high-frequency face-overlay scanline flicker above.
   - 2026-06-01 working tree: dark-mode load was reduced by probing with cheap luma/std while
     already dark and by rate-limiting dark logs, but hysteresis/debounce is still not implemented.
7. **Optional dark-mode cadence reduction**. If dark/covered operation still costs too much, slow
   the UHD/person-tracking loop while `dark_mode` is active (for example 250–500 ms instead of
   `kPeriodMs`=120). Keep this as a tuned trade-off: lower CPU/display pressure versus slower
   wake-up when a person re-enters the camera.
8. **Tuning knobs** (all compile-time constants): `kFlatStd`(10), `kDarkLuma`(8),
   `kTargetLuma`(110)/`kMaxGain`(3.0), `kAimHeadFrac`(0.25), `kConfirmHits`(3), assoc/coast/static
   timings in `person_track.h`, and the PiP box size 220×150 in `SetFaceOverlay`.

## Build / flash / debug notes (this machine: IDF v6.0)

- Build from `D:\vscode\stackchan\StackChan-dazo\firmware`: `. "$env:IDF_PATH\export.ps1"; idf.py build`
  with `$env:IDF_PATH = C:\Users\power\esp32\esp-idf` (target esp32s3). Flash: `idf.py -p COM3 flash`.
  In the Codex sandbox, if `ccache ... CreateProcess failed` or ninja build-log `Permission denied`
  appears, rerun with `$env:IDF_CCACHE_ENABLE="0"` and normal-user escalation. Verified 2026-06-01.
- **esp-dl 3.3.0 does NOT build under IDF v6.0 out of the box.** `managed_components/*` is
  gitignored, so after any component re-resolve / fullclean run
  **`python tools/patch_esp_dl_for_idf6.py`** (idempotent) before building, or the build breaks.
- `TIE728_BOOST` must stay defined or inference drops to ~300 ms (generic C path).
- **`idf.py monitor` needs a TTY → can't run from the agent.** To read logs from the agent, do a
  direct COM3 serial capture in PowerShell (`System.IO.Ports.SerialPort`, 115200, set
  `DtrEnable=$false`/`RtsEnable=$false` to avoid resetting the board). The detection log line is
  `det n=.. luma=.. std=.. locked=.. pend=.. miss=.. score=.. box=[..] -> DET/none`. See memory
  `serial-capture-tooling`.
- Partition layout changed (bigger app slots) → a full USB reflash is required; Wi-Fi creds
  survive (NVS offset unchanged).

## Process constraints

- Push/PR to **origin (dj-oyu) only**, never upstream (m5stack).
- Commit only when explicitly asked.
