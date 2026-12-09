// ESP-Mosaico（ESP32-S31）の板。液晶は CO5300（480×480 の AMOLED、QSPI）、タッチは CST9217、スピーカーは ES8311。
// ドライバーは BSP（next/esp-mosaico-bsp。python fetch_repos.py next/esp-mosaico-bsp）。首のサーボ・カメラ・マイクはない
#include <stdio.h>
#include <string.h>
#include "bsp/audio.h"
#include "bsp/display.h"
#include "bsp/esp_mosaico.h"
#include "devices/devices.h"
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
#include "freertos/semphr.h"
#include "riscv/rvruntime-frames.h"

static const char *TAG = "dev";

// panic の表示は UART0 にしか出ない（USB の CDC には出ない）。落ちた場所を、リセットで消えない RAM に残して、次の起動で USB に出す。
// 次に落ちるまで残すので、起動のたびに出る（ログは riscv32-esp-elf-addr2line -e build_mosaico/stackchan_next.elf で読む）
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

// ---------- 液晶（帯を 2 枚。1 枚を QSPI で送る間に、もう 1 枚を描く） ----------
static esp_lcd_panel_handle_t s_panel;
static SemaphoreHandle_t s_free;   // 送っていない帯の数
static uint16_t *s_band[2];

static bool IRAM_ATTR on_band_sent(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t *, void *) {
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_free, &woken);
    return woken == pdTRUE;
}
uint16_t *devices_band() {
    static int next;
    xSemaphoreTake(s_free, portMAX_DELAY);   // 帯は送った順に空くので、交互に使えばいつも空いている方になる
    return s_band[next ^= 1];
}
void devices_send_band(int y, uint16_t *px) {
    esp_err_t err = esp_lcd_panel_draw_bitmap(s_panel, 0, y, kW, y + kBandRows, px);
    if (err != ESP_OK) {
        static int errors;
        if (errors++ < 5) ESP_LOGW(TAG, "draw_bitmap y=%d: %s", y, esp_err_to_name(err));
        xSemaphoreGive(s_free);
    }
}

static void lcd_init() {
    for (uint16_t *&b : s_band) b = (uint16_t *)heap_caps_malloc(kW * kBandRows * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    assert(s_band[0] && s_band[1]);
    s_free = xSemaphoreCreateCounting(2, 2);
    bsp_display_config_t cfg = BSP_DISPLAY_DEFAULT_CONFIG();
    ESP_ERROR_CHECK(bsp_display_new(&cfg, &s_panel));
    esp_lcd_panel_io_callbacks_t cbs = {};
    cbs.on_color_trans_done = on_band_sent;
    ESP_ERROR_CHECK(esp_lcd_panel_io_register_event_callbacks(bsp_display_get_panel_io(), &cbs, nullptr));
    bsp_display_brightness_set(kBright);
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

// ---------- スピーカー（ES8311。48 kHz・16 bit・左右に、同じ音を直して送る） ----------
static constexpr int kOutRate = BSP_AUDIO_DEFAULT_SAMPLE_RATE;
static esp_codec_dev_handle_t s_spk;

static bool speaker_init() {
    s_spk = bsp_audio_codec_speaker_init();
    if (!s_spk) return false;
    esp_codec_dev_sample_info_t fs = {};
    fs.sample_rate = kOutRate;
    fs.bits_per_sample = 16;
    fs.channel = 2;
    if (esp_codec_dev_open(s_spk, &fs) != ESP_CODEC_DEV_OK) return s_spk = nullptr, false;
    esp_codec_dev_set_out_vol(s_spk, 60);
    return true;
}

void devices_play(int rate, const int16_t *pcm, size_t n) {
    static bool tried;
    if (!s_spk && !tried) {
        tried = true;
        if (!speaker_init()) ESP_LOGE(TAG, "スピーカーを開けない");
    }
    if (!s_spk || !pcm) return;
    static int16_t buf[2 * 512];   // 左右
    static int16_t last;
    static uint32_t phase;   // 前のサンプル last から次のサンプルまでの位置（16 bit の小数）
    const uint32_t step = (uint32_t)((uint64_t)rate * 65536 / kOutRate);
    for (size_t i = 0; i < n;) {
        size_t m = 0;
        while (i < n && m < sizeof buf / sizeof *buf) {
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

// ---------- ない部品 ----------
void devices_camera(bool on) { ESP_LOGI(TAG, "camera=%d（カメラはない）", on); }
size_t devices_camera_jpeg(uint8_t *) { return 0; }
bool devices_camera_gray(uint8_t *) { return false; }
void devices_servo(int, int, int) {}
int devices_servo_zero(int id) { return id == 1 ? 460 : 620; }
void devices_echo_probe(int) { ESP_LOGW(TAG, "マイクはまだない"); }
void devices_aec(bool) {}
bool devices_mic(bool) { return true; }
int devices_mic_read(int16_t *, int) { return 0; }
bool devices_marquee_on() { return false; }
void devices_marquee(const char *) {}
void charlcd_init() {}

int devices_console_read(uint8_t *c) { return mosaico_usb_read(c, 20); }

void devices_init() {
    if (mosaico_usb_init() != ESP_OK) ESP_LOGE(TAG, "USB のコンソールを始められない（ログは UART0 だけ）");
    lcd_init();
    touch_init();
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
