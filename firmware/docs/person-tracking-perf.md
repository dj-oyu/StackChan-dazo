# Person-tracking detection-rate baseline

On-device performance baseline for the UHD person-tracking loop
(`main/stackchan/vision/person_tracker.cpp`). Captured to understand what bounds
the detection cadence and where the headroom is, so future tuning targets the
right thing.

## Setup

- Target: ESP32-S3 (this device, COM3 @ 115200), agent **idle/tracking** mode
  (the tracker is suspended during a conversation via `setActive(false)`).
- Build: `kPeriodMs = 80` (inter-loop idle), `kPreviewPeriodMs = 500`,
  preview enabled, UHD w16 INT8 model, `CONFIG_TIE728_BOOST` on.
- Method: capture the serial log directly (`System.IO.Ports.SerialPort`, since
  `idf.py monitor` needs a TTY — see the serial-capture note) for 45 s, then
  derive stats from the per-loop `[PERF] tracker …` line and the `det n=…` line
  timestamps (`I (<uptime_ms>)`).
- Sample: 115 detection frames, **0 rejects, 0 dark frames, 0 reboots**.
  found-rate was ~15% only because the scene was mostly empty — this run
  measures *timing*, not tracking quality.

## Results (kPeriodMs = 80)

### Detection period / effective rate

| pct  | period | fps |
|------|--------|-----|
| best | 170 ms | 5.9 |
| p25  | 260 ms | 3.8 |
| **median** | **420 ms** | **2.4** |
| p75  | 470 ms | 2.1 |
| p90  | 580 ms | 1.7 |
| max  | 940 ms | 1.1 |
| avg  | 397 ms | 2.5 |

(period = `loop` work + the `kPeriodMs` idle that follows it)

### Per-loop breakdown (ms)

| field | min | p25 | med | p75 | p90 | max | avg |
|-------|----:|----:|----:|----:|----:|----:|----:|
| `detect_assoc` (inference) | 74 | 119 | **144** | 184 | 274 | 472 | 163 |
| `loop` (capture+infer+publish) | 85 | 146 | 238 | 342 | 383 | 614 | 250 |
| `preview_submit` (spans infer + LVGL publish) | 66 | 126 | 195 | 314 | 349 | 589 | 219 |
| `capture_total` | 19 | — | 22 | — | — | 152 | 31 |

### Preview-publish inflation (the median killer)

The preview is published at most every `kPreviewPeriodMs` (500 ms); splitting the
loops by whether a publish happened:

| frames | count | avg `loop` |
|--------|------:|-----------:|
| with preview publish | 40 (35%) | **357 ms** |
| no publish           | 74 (65%) | **192 ms** |

→ pushing the L8 mosaic to LVGL adds **~165 ms** to a loop (LVGL-lock + SPI-flush
contention with the avatar UI thread), and a third of all loops pay it.

## Conclusions

1. **Inference is the floor** — `detect_assoc` median 144 ms, ballooning to
   ~274 ms (p90) under core-0 load (shared memory-bus contention; the model is
   memory-stall bound reading its ~218 KB weights). Not reducible by loop tuning.
2. **The preview publish, not the idle delay, is what drags the median down**
   (357 ms publish loop vs 192 ms non-publish). `kPeriodMs` (80 ms) is a small,
   load-independent term.
3. Therefore the real lever to lift the *median* rate is **decoupling the preview
   publish from the detection loop** (or lowering `kPreviewPeriodMs`), not trimming
   `kPeriodMs`. Trimming the idle below ~80 ms buys little rate and costs core-1
   smoothness (it is the task's main yield to the equal-priority imu/headtouch and
   to IDLE1) — see the kPeriodMs discussion.

## Reproduce

Capture 45 s of `[PERF] tracker` + `det n=` lines from COM3, then for the period:

```
grep -E "det n=" log | grep -oE "I \([0-9]+\)" | grep -oE "[0-9]+" \
  | awk 'NR>1{d=$1-p; if(d>0&&d<5000) print d} {p=$1}' | sort -n \
  | awk '{a[NR]=$1;s+=$1} END{print "med="a[int(NR*0.5)+1]" avg="s/NR}'
```

(filter the one occasional negative delta from a mid-line serial read).
