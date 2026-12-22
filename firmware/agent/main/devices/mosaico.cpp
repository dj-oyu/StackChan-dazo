// ESP-Mosaico（ESP32-S31）の板。液晶は CO5300（480×480 の AMOLED、QSPI）、タッチは CST9217、スピーカーとマイクは ES8311。
// ドライバーは BSP（agent/esp-mosaico-bsp。python fetch_repos.py agent/esp-mosaico-bsp）。首は SG90 2 軸を選択可能。カメラは未対応
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "bsp/audio.h"
#include "bsp/display.h"
#include "bsp/esp_mosaico.h"
#include "devices/devices.h"
#include "devices/audio_memory.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_private/panic_internal.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mu.h"
#include "riscv/rvruntime-frames.h"

static const char *TAG = "dev";

// panic の表示は UART0 にしか出ない（USB の CDC には出ない）。落ちた場所を、リセットで消えない RAM に残して、次の起動で USB に出す。
// 次に落ちるまで残すので、起動のたびに出る（ログは riscv32-esp-elf-addr2line -e build_mosaico/stackchan-agent.elf で読む）
struct PanicLog { uint32_t magic, mepc, ra, sp, mcause, mtval; char task[16], reason[40]; uint32_t stack[24]; };
static __NOINIT_ATTR PanicLog s_panic;
constexpr uint32_t kPanicMagic = 0x50414e43;
extern "C" void __real_esp_panic_handler(panic_info_t *info);
extern "C" void __wrap_esp_panic_handler(panic_info_t *info) {
    const RvExcFrame *f = (const RvExcFrame *)info->frame;
    s_panic = {};
    if (f) s_panic.mepc = f->mepc, s_panic.ra = f->ra, s_panic.sp = f->sp, s_panic.mcause = f->mcause, s_panic.mtval = f->mtval;
    const char *t = pcTaskGetName(nullptr);
    if (t) strncpy(s_panic.task, t, sizeof s_panic.task - 1);
    if (info->reason) strncpy(s_panic.reason, info->reason, sizeof s_panic.reason - 1);
    const uint32_t *sp = (const uint32_t *)s_panic.sp;
    if (sp && !((uintptr_t)sp & 3) && (esp_ptr_internal(sp) || esp_ptr_external_ram(sp)))
        for (int i = 0; i < 24; i++) s_panic.stack[i] = sp[i];
    s_panic.magic = kPanicMagic;
    __real_esp_panic_handler(info);
}

static void panic_report() {
    if (s_panic.magic != kPanicMagic) return;
    s_panic.task[sizeof s_panic.task - 1] = s_panic.reason[sizeof s_panic.reason - 1] = 0;
    ESP_LOGW(TAG, "前の panic: %s（タスク %s）pc=0x%08lx ra=0x%08lx sp=0x%08lx mcause=0x%lx mtval=0x%08lx", s_panic.reason, s_panic.task,
             (unsigned long)s_panic.mepc, (unsigned long)s_panic.ra, (unsigned long)s_panic.sp, (unsigned long)s_panic.mcause, (unsigned long)s_panic.mtval);
    char line[24 * 11 + 1] = "";
    for (int i = 0; i < 24; i++) snprintf(line + strlen(line), sizeof line - strlen(line), " %08lx", (unsigned long)s_panic.stack[i]);
    ESP_LOGW(TAG, "前の panic のスタック:%s", line);
}

extern "C" esp_err_t mosaico_usb_init(void);
extern "C" int mosaico_usb_read(uint8_t *c, int timeout_ms);

static constexpr int kW = BSP_LCD_H_RES, kH = BSP_LCD_V_RES, kBright = 80;
static_assert(kH % kBandRows == 0, "帯は液晶を割り切る");

// ---------- 液晶（CO5300 は画面を自分で覚えている。mu が帯を描いて QSPI で送る） ----------
static void lcd_init() {
    esp_lcd_panel_handle_t panel;
    bsp_display_config_t cfg = BSP_DISPLAY_DEFAULT_CONFIG();
    ESP_ERROR_CHECK(bsp_display_new(&cfg, &panel));
    bsp_display_brightness_set(kBright);
    mu_config_t mc = {};   // 0 は mu の既定（スタック 8 KB）
    mc.panel = panel, mc.panel_kind = MU_PANEL_GRAM, mc.io = bsp_display_get_panel_io(), mc.width = kW, mc.height = kH;
    mc.strip_rows = kBandRows, mc.align = 2, mc.swap_bytes = true, mc.dcs = MU_DCS_QSPI;   // CO5300: 上位バイトが先、範囲の端は偶数の画素、帯は 1 つの書き込みで続けて送る
    mc.task_stack = 5 * 1024;   // 既定は 8 KB。使うのは 1.6 KB（2026-12-11、stacks）。内蔵 RAM は Wi-Fi の DMA と TLS に回す
    mc.task_core = 0, mc.task_prio = 1;        // コア 1 は文字起こし・マイク（7〜8）。描くのは主のタスクと同じコア
    ESP_ERROR_CHECK(mu_init(&mc));
}

void devices_display(bool on) {
    ESP_LOGI(TAG, "display=%d", on);
    bsp_display_brightness_set(on ? kBright : 0);
}

// ---------- タッチ（10 ms ごとに読む。画面を描いている間に触れてすぐ離しても見落とさないように、読むのは esp_timer） ----------
static esp_lcd_touch_handle_t s_touch;
static QueueHandle_t s_touches;

static void touch_poll(void *) {
    static TouchSample last;   // 最後にキューに入れたもの。いっぱいで入らなければ、次に入れ直す
    if (esp_lcd_touch_read_data(s_touch) != ESP_OK) return;
    esp_lcd_touch_point_data_t p[1];
    uint8_t n = 0;
    if (esp_lcd_touch_get_data(s_touch, p, &n, 1) != ESP_OK) n = 0;
    TouchSample now = {n > 0, (int16_t)(n ? p[0].x : last.x), (int16_t)(n ? p[0].y : last.y), esp_timer_get_time()};
    if (now.down == last.down && (!now.down || (now.x == last.x && now.y == last.y))) return;
    if (xQueueSend(s_touches, &now, 0) == pdTRUE) last = now;
}

static void touch_init() {
    s_touches = xQueueCreate(16, sizeof(TouchSample));
    if (bsp_touch_new(BSP_LCD_ROTATION_DEFAULT, &s_touch) != ESP_OK) {
        ESP_LOGW(TAG, "タッチが見つからない");
        return;
    }
    esp_timer_create_args_t args = {};
    args.callback = touch_poll;
    args.name = "touch";
    args.skip_unhandled_events = true;
    esp_timer_handle_t timer;
    ESP_ERROR_CHECK(esp_timer_create(&args, &timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(timer, 10 * 1000));
}

bool devices_touch(TouchSample *out) { return s_touches && xQueueReceive(s_touches, out, 0) == pdTRUE; }

// ---------- スピーカーとマイク（ES8311。どちらも 48 kHz・16 bit・左右。I2S のクロックを分け合うので同じ形で開く） ----------
// BSP は 1 つの ES8311 に、出す側と入れる側の 2 つの口を作る。開くたびに石を設定し直すので、起動の時に両方を開いておく
static constexpr int kOutRate = BSP_AUDIO_DEFAULT_SAMPLE_RATE;
static esp_codec_dev_handle_t s_spk, s_mic;

static void audio_init() {
    esp_codec_dev_sample_info_t fs = {};
    fs.sample_rate = kOutRate;
    fs.bits_per_sample = 16;
    fs.channel = 2;
    s_spk = bsp_audio_codec_speaker_init();
    s_mic = bsp_audio_codec_microphone_init();
    if (s_spk && esp_codec_dev_open(s_spk, &fs) != ESP_CODEC_DEV_OK) s_spk = nullptr;
    if (s_mic && esp_codec_dev_open(s_mic, &fs) != ESP_CODEC_DEV_OK) s_mic = nullptr;
    if (s_spk) esp_codec_dev_set_out_vol(s_spk, 100);   // 0〜100 が −50〜0 dB（BSP の PA 5 V・DAC 3.3 V の補正で +3.6 dB）。60（−16 dB）では小さすぎた
    if (s_mic) esp_codec_dev_set_in_gain(s_mic, 30.0f);   // BSP の例（audio_loopback）と同じ。小さくても文字起こしが音量を合わせる（listen.h の ep_offset）
    if (!s_spk) ESP_LOGE(TAG, "スピーカーを開けない");
    if (!s_mic) ESP_LOGE(TAG, "マイクを開けない");
}

static int16_t s_io[2 * 3 * 320];   // マイクと再生で共用

void devices_play(int rate, const int16_t *pcm, size_t n) {
    if (!s_spk || !pcm) return;
    int16_t *buf = s_io;   // 左右
    static int16_t last;
    static uint32_t phase;   // 前のサンプル last から次のサンプルまでの位置（16 bit の小数）
    const uint32_t step = (uint32_t)((uint64_t)rate * 65536 / kOutRate);
    for (size_t i = 0; i < n;) {
        size_t m = 0;
        while (i < n && m < 2 * 512) {
            if (phase >= 65536) { phase -= 65536; last = pcm[i++]; continue; }
            buf[m] = buf[m + 1] = (int16_t)(last + ((int32_t)(pcm[i] - last) * (int32_t)phase >> 16));
            m += 2;
            phase += step;
        }
        if (m) esp_codec_dev_write(s_spk, buf, m * sizeof *buf);
    }
}


// ---------- 辞書（flash の skk_dict 区画） ----------
const uint8_t *devices_dict(size_t *bytes) {
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "skk_dict");
    const void *base;
    static esp_partition_mmap_handle_t handle;
    if (!p || esp_partition_mmap(p, 0, p->size, ESP_PARTITION_MMAP_DATA, &base, &handle) != ESP_OK) return nullptr;
    *bytes = p->size;
    return (const uint8_t *)base;
}

// ---------- 電池（残量計 BQ27220） ----------
// BSP の bsp_battery_read は 15 項目を 1 つずつ読んで約 17 ms かかり、顔が 1 枚遅れるので、要る所だけを自分で続けて読む（設定は bsp_battery_init に任せる）。
// 充電の IC（TP4057）の様子は読めないので、電池の電流で見分ける。外の電源で動いていれば、電池からは流れ出ない
bool devices_battery(BatteryState *out) {
    static i2c_master_dev_handle_t gauge;
    if (!gauge) {
        i2c_device_config_t c = {};
        c.device_address = BSP_BATTERY_I2C_ADDR, c.scl_speed_hz = BSP_BATTERY_I2C_SPEED_HZ;
        if (!bsp_i2c_get_handle() || i2c_master_bus_add_device(bsp_i2c_get_handle(), &c, &gauge) != ESP_OK) return false;
    }
    constexpr uint16_t kPresent = 1 << 3, kFull = 1 << 9;   // BatteryStatus の BATTPRES と FC
    constexpr int kIdleMa = 3;                              // これより小さい電流は 0 とみなす
    const uint8_t run = 0x08, soc = 0x2C;                   // 0x08 から電圧・BatteryStatus・電流、0x2C が残量（どれも 2 バイト、下位が先）
    uint8_t r[6], p[2];
    if (i2c_master_transmit_receive(gauge, &run, 1, r, sizeof r, 50) != ESP_OK || i2c_master_transmit_receive(gauge, &soc, 1, p, sizeof p, 50) != ESP_OK) return false;
    const uint16_t status = r[2] | r[3] << 8;
    const int ma = (int16_t)(r[4] | r[5] << 8), percent = p[0] | p[1] << 8;
    if (!(status & kPresent) || percent > 100) return false;
    const bool full = ma >= -kIdleMa && ((status & kFull) || percent == 100);
    *out = {percent, !full && ma > kIdleMa, full};
    return true;
}

// ---------- ない部品 ----------
void devices_camera(bool on) { ESP_LOGI(TAG, "camera=%d（カメラはない）", on); }
size_t devices_camera_jpeg(uint8_t *) { return 0; }
bool devices_camera_gray(uint8_t *) { return false; }
#if CONFIG_SC_MOSAICO_SG90
// H1-4 が左右、H1-2 が上下。振動モーターと電源のタイマー 0・1 を避ける。
#include "driver/ledc.h"
#include "sg90.h"
static constexpr auto kMode = LEDC_LOW_SPEED_MODE;
static constexpr ledc_channel_t kServos[] = {LEDC_CHANNEL_6, LEDC_CHANNEL_7};
static constexpr unsigned duty(int us) { return (us * 16384u + 10000) / 20000; }

static bool sg90_init() {
    ledc_timer_config_t t = {};
    t.speed_mode = kMode;
    t.timer_num = LEDC_TIMER_3;
    t.duty_resolution = LEDC_TIMER_14_BIT;
    t.freq_hz = 50;
    t.clk_cfg = LEDC_AUTO_CLK;
    if (ledc_timer_config(&t) != ESP_OK) return false;
    for (int i = 0; i < 2; ++i) {
        ledc_channel_config_t c = {};
        c.gpio_num = i ? 46 : 47;
        c.speed_mode = kMode;
        c.channel = kServos[i];
        c.timer_sel = t.timer_num;
        c.duty = duty(1500);
        if (ledc_channel_config(&c) != ESP_OK) {
            if (i) ledc_stop(kMode, kServos[0], 0);
            return false;
        }
    }
    return true;
}

void devices_servo(int id, int raw, int) {
    static const bool ready = sg90_init();
    static bool reported;
    if (!reported) {
        ESP_LOGI(TAG, "SG90 G47/G46 %s %lu Hz", ready ? "ready" : "failed",
                 (unsigned long)(ready ? ledc_get_freq(kMode, LEDC_TIMER_3) : 0));
        reported = true;
    }
    if (!ready || id < 1 || id > 2) return;
    const int us = sg90_us(id, raw);
    static int sent[2] = {1500, 1500};
    if (!sg90_change(sent[id - 1], us)) return;
    const auto ch = kServos[id - 1];
    if (ledc_set_duty(kMode, ch, duty(us)) != ESP_OK || ledc_update_duty(kMode, ch) != ESP_OK)
        ESP_LOGE(TAG, "SG90 update failed %d", id);
    else sent[id - 1] = us;
    static int left[2] = {8, 8};
    if (left[id - 1] > 0) {
        --left[id - 1];
        ESP_LOGI(TAG, "SG90 %d %d us", id, us);
    }
}
#else
void devices_servo(int, int, int) {}
#endif
int devices_servo_zero(int id) { return id == 1 ? 460 : 620; }
// 内蔵 RAM の作業領域。使うのは読み上げだけ（文字起こしの esp-dl は PSRAM で動かし、マイクの DMA は I2S のドライバーが持つ）なので、取って渡すだけ
uint8_t *arena_init(size_t n) { return (uint8_t *)heap_caps_aligned_alloc(16, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }
void arena_lend(bool) {}
bool arena_return() { return true; }
bool arena_free() { return true; }

// マイク: 48 kHz の左右から、音の大きいほうの列を取り、FIR で 7 kHz より上を落として 16 kHz に間引く（文字起こしは 16 kHz・モノラル）
static constexpr int kDecim = 3, kTaps = 48;   // タップは 3 の倍数（間引きの位相ごとに同じ数）
static float s_fir[kTaps], s_hist[2 * kTaps];   // 係数と、入れた音の履歴（2 倍に持って、折り返さずに読む）
static int s_hpos;
static_assert(sizeof s_io == 2 * kDecim * 320 * sizeof(int16_t));   // 左右・48 kHz。stt.cpp が一度に読むのは 320 サンプル（20 ms）

// 48 kHz の左右を 20 ms 読み、16 kHz・モノラルにして pcm に書く（読むタスクだけが呼ぶ）
static int mic_read_raw(int16_t *pcm) {
    constexpr int n = 320;
    if (esp_codec_dev_read(s_mic, s_io, n * kDecim * 2 * sizeof *s_io) != ESP_CODEC_DEV_OK) return 0;
    int64_t el = 0, er = 0;
    for (int i = 0; i < n * kDecim; i++) el += s_io[2 * i] * s_io[2 * i], er += s_io[2 * i + 1] * s_io[2 * i + 1];
    const int ch = er > el;   // ES8311 のマイクは 1 つ。どちらの列に出るかは設定しだいなので、大きいほうを取る
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < kDecim; k++) {
            s_hpos = (s_hpos + kTaps - 1) % kTaps;
            s_hist[s_hpos] = s_hist[s_hpos + kTaps] = s_io[2 * (i * kDecim + k) + ch];
        }
        float y = 0;
        for (int j = 0; j < kTaps; j++) y += s_fir[j] * s_hist[s_hpos + j];
        pcm[i] = (int16_t)(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
    }
    return n;
}

// 聞いている間は、読むだけのタスクが I2S から休まず読んでリング（PSRAM、4 秒）にためる。
// I2S の DMA は 6 × 240 フレーム（48 kHz で 30 ms）しかなく、文字起こしのループが推論や Opus で 30 ms より長く止まると、
// その間の音が捨てられて、言葉の頭や途中が欠けていた（2026-12-11。lag 224〜692 ms）
static constexpr uint32_t kRing = 4 * 16000;
static_assert(sizeof audio_memory.input.ring == kRing * sizeof(int16_t));
static std::atomic<uint32_t> s_head;
static uint32_t s_tail;   // 書いた / 読んだサンプルの数（折り返さない通し番号）

static TaskHandle_t s_reader;
static uint32_t s_dropped;   // リングがあふれて捨てたサンプル（1 回聞くあいだ）

static void mic_reader(void *) {
    static int16_t pcm[320];
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        while (audio_gate.reading()) {
            int n = mic_read_raw(pcm);
            uint32_t h = s_head;
            for (int i = 0; i < n; i++) audio_memory.input.ring[h++ % kRing] = pcm[i];
            s_head = h;
        }
        audio_gate.drained();
    }
}

bool devices_mic(bool on) {
    if (on && s_fir[kTaps / 2] == 0) {   // 窓つき sinc（ハミング）。遮断 7 kHz
        float sum = 0;
        for (int i = 0; i < kTaps; i++) {
            float t = i - (kTaps - 1) / 2.0f, x = 2 * 7000.0f / kOutRate;
            s_fir[i] = (t == 0 ? x : sinf((float)M_PI * x * t) / ((float)M_PI * t)) * (0.54f - 0.46f * cosf(2 * (float)M_PI * i / (kTaps - 1)));
            sum += s_fir[i];
        }
        for (float &c : s_fir) c /= sum;
    }
    if (!s_mic) return !on;
    if (!on) {
        if (audio_gate.reading()) ESP_LOGI(TAG, "マイク: リングがあふれて捨てた %u サンプル", (unsigned)s_dropped);
        if (!audio_gate.idle()) {
            audio_gate.stop();
            while (!audio_gate.idle()) vTaskDelay(1);
        }
        return true;
    }
    if (!audio_gate.idle()) return false;
    if (!s_reader)   // I2S を読む間は寝ているので、文字起こし（優先度 8）より上・ネットワーク（18〜23）より下の 10 にして、同じコア 1 で動かす
        xTaskCreatePinnedToCoreWithCaps(mic_reader, "mic", 4096, nullptr, 10, &s_reader, 1, MALLOC_CAP_SPIRAM);
    if (!s_reader) return false;
    memset(s_hist, 0, sizeof s_hist), s_hpos = 0;
    s_tail = s_head, s_dropped = 0;
    audio_gate.start();
    xTaskNotifyGive(s_reader);
    return true;
}

int devices_mic_read(int16_t *pcm, int n) {
    if (!s_mic || !audio_gate.reading()) return vTaskDelay(pdMS_TO_TICKS(20)), 0;
    if (n > 320) n = 320;
    while (audio_gate.reading() && s_head - s_tail < (uint32_t)n) vTaskDelay(pdMS_TO_TICKS(5));
    uint32_t have = s_head - s_tail;
    if (have > kRing - 320) s_dropped += have - (kRing - 320), s_tail = s_head - (kRing - 320);   // 追いつけなかった古い分は捨てる
    if (have < (uint32_t)n) return 0;
    for (int i = 0; i < n; i++) pcm[i] = audio_memory.input.ring[(s_tail + i) % kRing];
    s_tail += n;
    return n;
}
bool devices_marquee_on() { return false; }
void devices_marquee(const char *) {}
void charlcd_init() {}

int devices_console_read(uint8_t *c) { return mosaico_usb_read(c, 20); }

void devices_init() {
    if (mosaico_usb_init() != ESP_OK) ESP_LOGE(TAG, "USB のコンソールを始められない（ログは UART0 だけ）");
    lcd_init();
    touch_init();
    audio_init();
    if (bsp_battery_init() != ESP_OK) ESP_LOGW(TAG, "電池の残量計が見つからない");
    // 落ちたときの panic の表示は UART0 にしか出ない（USB の CDC には出ない）ので、前のリセットの理由だけでもここに出す
    static const char *const kReason[] = {"unknown", "poweron", "ext", "sw", "panic", "int_wdt", "task_wdt", "wdt", "deepsleep", "brownout", "sdio", "usb", "jtag", "efuse", "pwr_glitch", "cpu_lockup"};
    const esp_reset_reason_t r = esp_reset_reason();
    ESP_LOGI(TAG, "ESP-Mosaico: 液晶 %dx%d、前のリセット: %s", kW, kH, (unsigned)r < sizeof kReason / sizeof *kReason ? kReason[r] : "?");
    panic_report();
    static esp_timer_handle_t again;   // 起動の直後は、PC が USB を開き直す前でログが落ちることがあるので、10 秒後にもう一度
    esp_timer_create_args_t a = {};
    a.callback = [](void *) { panic_report(); }, a.name = "panic_log";
    if (esp_timer_create(&a, &again) == ESP_OK) esp_timer_start_once(again, 10 * 1000 * 1000);
}
