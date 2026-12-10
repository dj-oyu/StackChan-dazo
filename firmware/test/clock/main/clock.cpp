// 実機のクロックで face3d を測る。出力は「CLK」で始まる行（USB のシリアル。test/clock/run.py が読んで、命令ごとにまとめる）。
//  1. 命令ごとの遅れ: 同じ命令を 64 個並べて、1 個あたりのクロック。dep は前の答えを使う（遅れ）、ind は使わない（間隔）
//  2. 顔を 1 枚描くクロック（face3d_update と face3d_band）。S3 は性能カウンターで、命令数と止まった理由ごとのクロックも
//  3. 描いている間、タイマーの割り込みで、そのとき実行していた命令の番地を集める（多く当たった命令ほど時間を食っている）
// 顔は mu_suite と同じ決まった刻みで動かすので、毎回同じ絵を同じ順に描く
#include <stdio.h>
#include <string.h>
#include <algorithm>
#include "driver/gptimer.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "face3d.h"
#include "jsample.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#if CONFIG_IDF_TARGET_ESP32S3
#include "xtensa/xt_perf_consts.h"
#include "xtensa_context.h"
#include "xtensa_perfmon_access.h"
static const char *kChip = "esp32s3";
static constexpr int kBand = 10;   // CoreS3 の帯
#else
#include "riscv/rvruntime-frames.h"
static const char *kChip = "esp32s31";
static constexpr int kBand = 8;    // ESP-Mosaico の帯
#endif
extern "C" void *volatile pxCurrentTCBs[];   // 割り込みに入ったとき、各タスクの TCB の先頭に、退避した場所（例外フレーム）が書かれる

static inline uint32_t cyc() { return esp_cpu_get_cycle_count(); }

// ---------- 1. 命令ごとの遅れ ----------
static constexpr int kReps = 256;
#define R64(s) ".rept 64\n" s "\n.endr\n"
template <class F> static float per_insn(F f) {
    f();   // 1 回目は命令キャッシュに載せるだけ
    const uint32_t t0 = cyc();
    for (int i = 0; i < kReps; i++) f();
    return (cyc() - t0) / (64.f * kReps);
}
static void insn_table() {
    static uint32_t self_int;                                    // 自分の番地を持つ語（たどるたびに読みを待つ）
    uint32_t *self_ext = (uint32_t *)heap_caps_malloc(64, MALLOC_CAP_SPIRAM);
    uint16_t *st_int = (uint16_t *)heap_caps_malloc(64, MALLOC_CAP_INTERNAL), *st_ext = (uint16_t *)heap_caps_malloc(64, MALLOC_CAP_SPIRAM);
    self_int = (uint32_t)&self_int, *self_ext = (uint32_t)self_ext;
    uint32_t x = 12345, y = 3, p;
    uint32_t t = 0;
    struct Row { const char *name; float c; };
    Row rows[40];
    int n = 0;
#define T(name, ...) rows[n++] = {name, per_insn([&] { __VA_ARGS__; })}
#if CONFIG_IDF_TARGET_ESP32S3
    T("nop", asm volatile(R64("nop")));
    T("add dep", asm volatile(R64("add %0, %0, %1") : "+r"(x) : "r"(y)));
    T("addx2 dep", asm volatile(R64("addx2 %0, %0, %1") : "+r"(x) : "r"(y)));
    T("srai dep", asm volatile(R64("srai %0, %0, 0") : "+r"(x)));
    T("min dep", asm volatile(R64("min %0, %0, %1") : "+r"(x) : "r"(y)));
    T("clamps dep", asm volatile(R64("clamps %0, %0, 15") : "+r"(x)));
    T("sext dep", asm volatile(R64("sext %0, %0, 15") : "+r"(x)));
    T("mull dep", asm volatile(R64("mull %0, %0, %1") : "+r"(x) : "r"(y)));
    T("mull ind", asm volatile(R64("mull %0, %1, %1") : "=&r"(t) : "r"(y)));
    T("mul16s dep", asm volatile(R64("mul16s %0, %0, %1") : "+r"(x) : "r"(y)));
    T("quos dep", asm volatile(R64("quos %0, %0, %1") : "+r"(x) : "r"(y)));
    p = (uint32_t)&self_int;
    T("l32i chase int", asm volatile(R64("l32i %0, %0, 0") : "+r"(p)));
    p = (uint32_t)self_ext;
    T("l32i chase psram", asm volatile(R64("l32i %0, %0, 0") : "+r"(p)));
    T("l16ui ind int", asm volatile(R64("l16ui %0, %1, 0") : "=&r"(t) : "r"(st_int)));
    T("l16ui+add int", asm volatile(R64("l16ui %0, %2, 0\n add %1, %1, %0") : "=&r"(t), "+r"(x) : "r"(st_int)));
    T("l16ui+add psram", asm volatile(R64("l16ui %0, %2, 0\n add %1, %1, %0") : "=&r"(t), "+r"(x) : "r"(st_ext)));
    T("s16i int", asm volatile(R64("s16i %0, %1, 0") : : "r"(y), "r"(st_int) : "memory"));
    T("s16i psram", asm volatile(R64("s16i %0, %1, 0") : : "r"(y), "r"(st_ext) : "memory"));
    T("s16i+l16ui int", asm volatile(R64("s16i %1, %2, 0\n l16ui %0, %2, 2") : "=&r"(t) : "r"(y), "r"(st_int) : "memory"));
    T("branch taken", asm volatile(R64("beqz %0, 1f\n 1:") : : "r"(0)));
    T("branch not", asm volatile(R64("bnez %0, 1f\n 1:") : : "r"(0)));
    T("j", asm volatile(R64("j 1f\n 1:")));
    T("l16ui+branch int", asm volatile(R64("l16ui %0, %1, 0\n blt %0, %2, 1f\n 1:") : "=&r"(t) : "r"(st_int), "r"(y)));
#else
    T("nop", asm volatile(R64("nop")));
    T("add dep", asm volatile(R64("add %0, %0, %1") : "+r"(x) : "r"(y)));
    T("sh1add dep", asm volatile(R64("sh1add %0, %0, %1") : "+r"(x) : "r"(y)));
    T("srai dep", asm volatile(R64("srai %0, %0, 0") : "+r"(x)));
    T("min dep", asm volatile(R64("min %0, %0, %1") : "+r"(x) : "r"(y)));
    T("sext.h dep", asm volatile(R64("sext.h %0, %0") : "+r"(x)));
    T("mul dep", asm volatile(R64("mul %0, %0, %1") : "+r"(x) : "r"(y)));
    T("mul ind", asm volatile(R64("mul %0, %1, %1") : "=&r"(t) : "r"(y)));
    T("mulh dep", asm volatile(R64("mulh %0, %0, %1") : "+r"(x) : "r"(y)));
    T("div dep", asm volatile(R64("div %0, %0, %1") : "+r"(x) : "r"(y)));
    p = (uint32_t)&self_int;
    T("lw chase int", asm volatile(R64("lw %0, 0(%0)") : "+r"(p)));
    p = (uint32_t)self_ext;
    T("lw chase psram", asm volatile(R64("lw %0, 0(%0)") : "+r"(p)));
    T("lhu ind int", asm volatile(R64("lhu %0, 0(%1)") : "=&r"(t) : "r"(st_int)));
    T("lhu+add int", asm volatile(R64("lhu %0, 0(%2)\n add %1, %1, %0") : "=&r"(t), "+r"(x) : "r"(st_int)));
    T("lhu+add psram", asm volatile(R64("lhu %0, 0(%2)\n add %1, %1, %0") : "=&r"(t), "+r"(x) : "r"(st_ext)));
    T("sh int", asm volatile(R64("sh %0, 0(%1)") : : "r"(y), "r"(st_int) : "memory"));
    T("sh psram", asm volatile(R64("sh %0, 0(%1)") : : "r"(y), "r"(st_ext) : "memory"));
    T("sh+lhu int", asm volatile(R64("sh %1, 0(%2)\n lhu %0, 2(%2)") : "=&r"(t) : "r"(y), "r"(st_int) : "memory"));
    T("branch taken", asm volatile(R64("beqz %0, 1f\n 1:") : : "r"(0)));
    T("branch not", asm volatile(R64("bnez %0, 1f\n 1:") : : "r"(0)));
    T("j", asm volatile(R64("j 1f\n 1:")));
    T("lhu+branch int", asm volatile(R64("lhu %0, 0(%1)\n blt %0, %2, 1f\n 1:") : "=&r"(t) : "r"(st_int), "r"(y)));
#endif
#undef T
    for (int i = 0; i < n; i++) printf("CLK insn %-20s %6.2f\n", rows[i].name, rows[i].c);
    heap_caps_free(self_ext), heap_caps_free(st_int), heap_caps_free(st_ext);
}

// ---------- 2. 顔を描く ----------
static uint16_t *s_px;   // 帯（実機の mu と同じ、内部 RAM の DMA に使える所）
static FaceInput s_face;
static uint32_t s_upd, s_draw;   // 最後の 1 枚のクロック
static bool s_rain;   // 考え中の文字の雨を出す場面（コード入りの返事を、届いたように少しずつ渡す）
static void rain_feed() {
    static const char kText[] = "明日の東京の天気を調べています。晴れ時々くもり、最高気温は18度の見込みです。\\n"
        "```python\\ndef forecast(city, day):\\n    data = api.get_weather(city)\\n    return data.temp[day]\\n\\n"
        "print(forecast(\\\"tokyo\\\", 1))\\n```\\n傘はいらなさそうですね。ほかに知りたいことはありますか？";
    static jsample_state st;
    static int at;
    jsg_t g[48];
    const int span = (int)sizeof kText - 1;
    if (at >= span) at = 0, st = {};
    const int n = jsample(&st, kText + at, at + 24 < span ? 24 : span - at, 6, g, 48);
    at += 24;
    face3d_think_feed(g, n);
}
static void face_frame(int i);
static void face_setup(bool hood) {
    face3d_init();
    s_face = {};
    s_face.battery = 1, s_face.hood = hood, s_face.gesture = hood ? GESTURE_WAVE : GESTURE_NONE;
    s_face.think = s_rain ? 1 : 0;
    if (s_rain) for (int i = 0; i < 40; i++) face_frame(i);   // 雨が出きるまで（約 0.8 秒）回してから測る
}
static void face_frame(int i) {
    s_face.emotion = (FaceEmotion)(i / 10 % FACE_EMOTIONS), s_face.yaw = 0.3f * ((i % 20) / 10.0f - 1);
    uint32_t t0 = cyc();
    if (s_rain) rain_feed();
    face3d_update(s_face, 1 / 30.0f);
    uint32_t t1 = cyc();
    for (int y = 0; y < kFaceH; y += kBand) face3d_band(y, kBand, s_px);
    s_upd = t1 - t0, s_draw = cyc() - t1;
}
static constexpr int kFrames = 60;
static void face_clock(const char *scene, bool hood) {
    face_setup(hood);
    uint64_t upd = 0, draw = 0;
    uint32_t lo = UINT32_MAX, hi = 0;
    for (int i = 0; i < kFrames; i++) {
        face_frame(i);
        if (i) upd += s_upd, draw += s_draw, lo = std::min(lo, s_draw), hi = std::max(hi, s_draw);
    }
    printf("CLK face %s frames %d update %lu draw %lu min %lu max %lu (cycles avg)\n", scene, kFrames - 1, (unsigned long)(upd / (kFrames - 1)),
           (unsigned long)(draw / (kFrames - 1)), (unsigned long)lo, (unsigned long)hi);
#if CONFIG_IDF_TARGET_ESP32S3
    // 性能カウンターは 2 つ。0 はクロック、1 を数えるものごとに替えて、同じ 60 枚を描き直す
    struct Ev { const char *name; uint16_t sel, mask; };
    static const Ev kEv[] = {
        {"insn", XTPERF_CNT_INSN, XTPERF_MASK_INSN_ALL},
        {"branch_taken", XTPERF_CNT_INSN, XTPERF_MASK_INSN_BRANCH_TAKEN},
        {"d_stall_all", XTPERF_CNT_D_STALL, XTPERF_MASK_D_STALL_ALL},
        {"d_stall_cache_miss", XTPERF_CNT_D_STALL, XTPERF_MASK_D_STALL_CACHE_MISS},
        {"d_stall_store_buf_full", XTPERF_CNT_D_STALL, XTPERF_MASK_D_STALL_STORE_BUF_FULL},
        {"d_stall_store_buf_conflict", XTPERF_CNT_D_STALL, XTPERF_MASK_D_STALL_STORE_BUF_CONFLICT},
        {"d_stall_bank_conflict", XTPERF_CNT_D_STALL, XTPERF_MASK_D_STALL_BANK_CONFLICT},
        {"d_stall_busy", XTPERF_CNT_D_STALL, XTPERF_MASK_D_STALL_BUSY},
        {"i_stall_all", XTPERF_CNT_I_STALL, XTPERF_MASK_I_STALL_ALL},
        {"i_stall_cache_miss", XTPERF_CNT_I_STALL, XTPERF_MASK_I_STALL_CACHE_MISS},
        {"i_stall_mul", XTPERF_CNT_I_STALL, XTPERF_MASK_I_STALL_ITERATIVE_MUL},
        {"i_stall_div", XTPERF_CNT_I_STALL, XTPERF_MASK_I_STALL_ITERATIVE_DIV},
        {"bubbles_all", XTPERF_CNT_BUBBLES, XTPERF_MASK_BUBBLES_ALL},
        {"bubbles_reg_dep", XTPERF_CNT_BUBBLES, XTPERF_MASK_BUBBLES_R_HOLD_REG_DEP},
        {"bubbles_cti", XTPERF_CNT_BUBBLES, XTPERF_MASK_BUBBLES_CTI},
        {"bubbles_dcache_miss", XTPERF_CNT_BUBBLES, XTPERF_MASK_BUBBLES_R_HOLD_D_CACHE_MISS},
        {"bubbles_store_release", XTPERF_CNT_BUBBLES, XTPERF_MASK_BUBBLES_R_HOLD_STORE_RELEASE},
        {"exr_all", XTPERF_CNT_EXR, XTPERF_MASK_EXR_ALL},
    };
    for (const Ev &e : kEv) {
        face_setup(hood);
        face_frame(0);
        uint64_t c0 = 0, c1 = 0;
        for (int i = 1; i < kFrames; i++) {
            s_face.emotion = (FaceEmotion)(i / 10 % FACE_EMOTIONS), s_face.yaw = 0.3f * ((i % 20) / 10.0f - 1);
            if (s_rain) rain_feed();
            face3d_update(s_face, 1 / 30.0f);
            xtensa_perfmon_stop();
            xtensa_perfmon_init(0, XTPERF_CNT_CYCLES, XTPERF_MASK_CYCLES, 0, -1);
            xtensa_perfmon_init(1, e.sel, e.mask, 0, -1);
            xtensa_perfmon_reset(0), xtensa_perfmon_reset(1);
            xtensa_perfmon_start();
            for (int y = 0; y < kFaceH; y += kBand) face3d_band(y, kBand, s_px);
            xtensa_perfmon_stop();
            c0 += xtensa_perfmon_value(0), c1 += xtensa_perfmon_value(1);
        }
        printf("CLK perf %s %-28s %10lu per frame (cycles %lu)\n", scene, e.name, (unsigned long)(c1 / (kFrames - 1)),
               (unsigned long)(c0 / (kFrames - 1)));
    }
#else
    face_setup(hood);
    face_frame(0);
    uint64_t c = 0, r = 0;
    for (int i = 1; i < kFrames; i++) {
        s_face.emotion = (FaceEmotion)(i / 10 % FACE_EMOTIONS), s_face.yaw = 0.3f * ((i % 20) / 10.0f - 1);
        if (s_rain) rain_feed();
        face3d_update(s_face, 1 / 30.0f);
        uint32_t c0 = cyc(), r0;
        asm volatile("csrr %0, minstret" : "=r"(r0));
        for (int y = 0; y < kFaceH; y += kBand) face3d_band(y, kBand, s_px);
        uint32_t r1;
        asm volatile("csrr %0, minstret" : "=r"(r1));
        c += cyc() - c0, r += r1 - r0;
    }
    printf("CLK perf %s %-28s %10lu per frame (cycles %lu)\n", scene, "insn", (unsigned long)(r / (kFrames - 1)), (unsigned long)(c / (kFrames - 1)));
#endif
}

// ---------- 3. 命令の番地を集める ----------
static constexpr uint32_t kMaxPc = 160000;
static uint32_t *s_pcs;
static uint32_t s_npc, s_other;   // 割り込みが書き、止めてから読む
static void *s_me;
static bool IRAM_ATTR on_alarm(gptimer_handle_t, const gptimer_alarm_event_data_t *, void *) {
    void *tcb = pxCurrentTCBs[esp_cpu_get_core_id()];
    if (tcb != s_me) return s_other = s_other + 1, false;
    const uint32_t *frame = *(const uint32_t *const *)tcb;   // TCB の先頭 = pxTopOfStack = 割り込みに入ったときの例外フレーム
#if CONFIG_IDF_TARGET_ESP32S3
    const uint32_t pc = ((const XtExcFrame *)frame)->pc;
#else
    const uint32_t pc = ((const RvExcFrame *)frame)->mepc;
#endif
    const uint32_t k = s_npc;
    if (k < kMaxPc) s_pcs[k] = pc, s_npc = k + 1;
    return false;
}
static void sample(const char *scene, bool hood, gptimer_handle_t tm) {
    face_setup(hood);
    face_frame(0);
    s_npc = s_other = 0;
    uint64_t draw = 0;
    int frames = 0;
    gptimer_start(tm);
    for (int i = 1; *(volatile uint32_t *)&s_npc < kMaxPc - 2000; i++, frames++) {
        face_frame(i % kFrames + 1);   // 同じ 60 枚を繰り返す
        draw += s_draw + s_upd;
    }
    gptimer_stop(tm);
    const uint32_t n = s_npc;
    std::sort(s_pcs, s_pcs + n);
    printf("CLK samples %s %lu other %lu frames %d cycles %llu\n", scene, (unsigned long)n, (unsigned long)s_other, frames, (unsigned long long)draw);
    for (uint32_t i = 0; i < n;) {
        uint32_t j = i;
        while (j < n && s_pcs[j] == s_pcs[i]) j++;
        printf("CLK pc %08lx %lu\n", (unsigned long)s_pcs[i], (unsigned long)(j - i));
        i = j;
    }
    printf("CLK samples_end %s\n", scene);
}

static void bench(void *) {
    s_me = xTaskGetCurrentTaskHandle();
    s_px = (uint16_t *)heap_caps_malloc(kFaceW * kBand * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    s_pcs = (uint32_t *)heap_caps_malloc(kMaxPc * 4, MALLOC_CAP_SPIRAM);
    gptimer_handle_t tm = nullptr;
    for (int run = 1;; run++) {   // 何度でも繰り返す（読む側は「CLK start」から「CLK end」までを取る）
    printf("CLK start run %d chip %s cpu_mhz %d core %d face %dx%d band %d\n", run, kChip, CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, esp_cpu_get_core_id(), kFaceW,
           kFaceH, kBand);
    insn_table();
    face_clock("face", false);
    face_clock("face_hood_hands", true);
    s_rain = true;
    face_clock("rain", false);
    face_clock("rain_hood_hands", true);
    s_rain = false;
    // 割り込みは、描いているタスクと同じコアで受ける（このタスクで作る）。間隔は 37.3 us（フレームの刻みと揃わない半端な値）
    if (!tm) {
    gptimer_config_t tc = {};
    tc.clk_src = GPTIMER_CLK_SRC_DEFAULT, tc.direction = GPTIMER_COUNT_UP, tc.resolution_hz = 10 * 1000 * 1000;
    ESP_ERROR_CHECK(gptimer_new_timer(&tc, &tm));
    gptimer_alarm_config_t ac = {};
    ac.alarm_count = 373, ac.flags.auto_reload_on_alarm = true;
    ESP_ERROR_CHECK(gptimer_set_alarm_action(tm, &ac));
    gptimer_event_callbacks_t cb = {};
    cb.on_alarm = on_alarm;
    ESP_ERROR_CHECK(gptimer_register_event_callbacks(tm, &cb, nullptr));
    ESP_ERROR_CHECK(gptimer_enable(tm));
    }
    sample("face", false, tm);
    sample("face_hood_hands", true, tm);
    s_rain = true;
    sample("rain", false, tm);
    sample("rain_hood_hands", true, tm);
    s_rain = false;
    printf("CLK end\n");
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(2000));
    }
}


extern "C" void app_main() {
    vTaskDelay(pdMS_TO_TICKS(1500));   // USB のシリアルを開く間を置く
    xTaskCreatePinnedToCore(bench, "bench", 8192, nullptr, 5, nullptr, 0);   // 実機と同じく、顔はコア 0 で描く
}
