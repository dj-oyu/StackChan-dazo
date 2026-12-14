// 画面出力なしで更新・塗りを別々に測る。比較したいのは顔なので文字の雨はリンクしない。
#include "rain.h"
#include "esp_cpu.h"
#include <cstdio>

bool g_rain_on;
void rain_reset() {}
void rain_update(float, bool, float) {}
uint16_t rain_bg(uint16_t c) { return c; }
void rain_row(int, uint16_t *) {}
void rain_changed(int *, int *) {}

// agent/main/devices/devices.h と同じ帯の高さ
static constexpr int rows = kFaceW == 480 ? 8 : 10;
static_assert(rows <= kFaceBandRows && kFaceH % rows == 0);
alignas(4) static uint16_t pixels[kFaceW * rows];

extern "C" void app_main() {
    face3d_init();
    FaceInput in = {};
    in.battery = 1;
#ifdef FACE3D_SWEEP
    constexpr int frames = 48;
#else
    constexpr int frames = 8;
#endif
    for (int i = 0; i < frames; i++) {
        in.hood = i & 1;
        in.yaw = i >= 2 ? 0.43633f : 0;
        in.pitch = -in.yaw;
        if (i >= 4) {
            in.gesture = GESTURE_WAVE;
            in.mouth.open = 0.6f;
            in.yaw = 0.2f;
            in.pitch = 0.1f;
        }
        if (i >= 6) {
            in.shadow = 0.7f;
            in.mark = MARK_HEART;
        }
        if (i >= 8) {
            in.hood = true;
            in.yaw = ((i - 8) % 8 - 3.5f) * 0.16f;
            in.pitch = ((i - 8) / 8 - 2) * 0.25f;
            in.mouth.open = (i % 5) * 0.25f;
        }
        unsigned start = esp_cpu_get_cycle_count();
        face3d_update(in, 1.0f / 30);
        unsigned update = esp_cpu_get_cycle_count() - start, draw = 0, hash = 0;
        for (int y = 0; y < kFaceH; y += rows) {
            start = esp_cpu_get_cycle_count();
            face3d_band(y, rows, pixels);
            draw += esp_cpu_get_cycle_count() - start;
            for (uint16_t p : pixels) hash = hash * 33 + p;
        }
        printf("FRAME %d %u %u %08x\n", i, update, draw, hash);
    }
}
