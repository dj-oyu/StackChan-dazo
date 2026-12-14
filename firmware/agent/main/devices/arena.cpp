// 内蔵 RAM の作業領域（アリーナ）。起動の最初に連続で 1 つ取り、同時に動かないものどうしで順に使う。
// 使うものは仕様の arenaUsers で数えて 1 つまで（mode.cpp の sync が、止めてから始める順で渡す）。
// 読み上げは丸ごと使う。カメラのように、よそのコードが中で確保するものには、始める間だけ貸す:
// そのタスクが内蔵 RAM に取る 1 KB 以上の塊を、作業領域から順に切り出す（確保と解放の関数を --wrap で差し替える）。
// 小さな塊は、割り込みや DMA の管理のように、止めても残るものや、ほかと共有するものがあるので、ふつうのヒープから取る。
// 作業領域の中を指す解放は数えるだけにして、全部返ったら次の持ち主に渡せる
#include <stdarg.h>
#include <string.h>
#include "devices/devices.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "arena";
static constexpr size_t kMin = 1024;   // これより小さい確保は貸さない
static uint8_t *s_base;
static size_t s_size, s_used;
static int s_live;                     // 切り出して、まだ返っていない塊の数
static TaskHandle_t s_borrower;        // 貸している相手のタスク（いなければ nullptr）
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

uint8_t *arena_init(size_t n) {
    s_base = (uint8_t *)heap_caps_aligned_alloc(16, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_size = s_base ? n : 0;
    ESP_LOGI(TAG, "内蔵 RAM に %u B %s", (unsigned)n, s_base ? "取った" : "取れなかった");
    return s_base;
}

bool arena_free() { return s_used == 0; }

void arena_lend(bool on) {
    s_borrower = on ? xTaskGetCurrentTaskHandle() : nullptr;
    if (!on) ESP_LOGI(TAG, "貸した: %u B（%d 個）", (unsigned)s_used, s_live);
}

bool arena_return() {
    portENTER_CRITICAL(&s_mux);
    bool all = s_live == 0;
    if (all) s_used = 0;
    portEXIT_CRITICAL(&s_mux);
    if (!all) ESP_LOGE(TAG, "%d 個が返っていないので、次の持ち主に渡さない", s_live);
    return all;
}

static void *take(size_t n, size_t align, uint32_t caps) {
    if (!s_borrower || n < kMin || (caps & MALLOC_CAP_SPIRAM) || xTaskGetCurrentTaskHandle() != s_borrower) return nullptr;
    if (align < 16) align = 16;
    portENTER_CRITICAL(&s_mux);
    size_t at = (s_used + align - 1) & ~(align - 1);
    void *p = at + n <= s_size ? s_base + at : nullptr;
    if (p) s_used = at + n, s_live++;
    portEXIT_CRITICAL(&s_mux);
    return p;   // 足りなければ nullptr（ふつうのヒープから取る）
}

static bool give_back(void *p) {
    if (!s_base || (uint8_t *)p < s_base || (uint8_t *)p >= s_base + s_size) return false;
    portENTER_CRITICAL(&s_mux);
    s_live--;
    portEXIT_CRITICAL(&s_mux);
    return true;
}

static void *zeroed(void *p, size_t n) { return p ? memset(p, 0, n) : nullptr; }

extern "C" {
void *__real_malloc(size_t n);
void *__real_calloc(size_t k, size_t n);
void __real_free(void *p);
void *__real_heap_caps_malloc(size_t n, uint32_t caps);
void *__real_heap_caps_calloc(size_t k, size_t n, uint32_t caps);
void *__real_heap_caps_aligned_alloc(size_t align, size_t n, uint32_t caps);
void *__real_heap_caps_aligned_calloc(size_t align, size_t k, size_t n, uint32_t caps);
void __real_heap_caps_free(void *p);

void *__wrap_malloc(size_t n) {
    void *p = take(n, 16, 0);
    return p ? p : __real_malloc(n);
}
void *__wrap_calloc(size_t k, size_t n) {
    void *p = n && k <= SIZE_MAX / n ? zeroed(take(k * n, 16, 0), k * n) : nullptr;
    return p ? p : __real_calloc(k, n);
}
void *__wrap_heap_caps_malloc(size_t n, uint32_t caps) {
    void *p = take(n, 16, caps);
    return p ? p : __real_heap_caps_malloc(n, caps);
}
void *__wrap_heap_caps_calloc(size_t k, size_t n, uint32_t caps) {
    void *p = n && k <= SIZE_MAX / n ? zeroed(take(k * n, 16, caps), k * n) : nullptr;
    return p ? p : __real_heap_caps_calloc(k, n, caps);
}
void *__wrap_heap_caps_aligned_alloc(size_t align, size_t n, uint32_t caps) {
    void *p = take(n, align, caps);
    return p ? p : __real_heap_caps_aligned_alloc(align, n, caps);
}
void *__wrap_heap_caps_aligned_calloc(size_t align, size_t k, size_t n, uint32_t caps) {
    void *p = n && k <= SIZE_MAX / n ? zeroed(take(k * n, align, caps), k * n) : nullptr;
    return p ? p : __real_heap_caps_aligned_calloc(align, k, n, caps);
}
// caps を順に試す（JPEG の符号器が使う）。元の関数は可変長の引数を渡し直せないので、同じことをここでする
void *__wrap_heap_caps_calloc_prefer(size_t k, size_t n, size_t num, ...) {
    va_list ap;
    va_start(ap, num);
    void *p = nullptr;
    for (size_t i = 0; i < num && !p; i++) p = __wrap_heap_caps_calloc(k, n, va_arg(ap, uint32_t));
    va_end(ap);
    return p;
}
void __wrap_free(void *p) {
    if (!give_back(p)) __real_free(p);
}
void __wrap_heap_caps_free(void *p) {
    if (!give_back(p)) __real_heap_caps_free(p);
}
}
