#pragma once
#include <stdint.h>
#include <stddef.h>

// UYVY の中央を出力と同じ縦横比に切り、JPEG 用の Y0 U Y1 V に並べる。
inline bool camera_scale(const uint8_t *src, size_t size, unsigned w, unsigned h, unsigned stride,
                         uint8_t *out, unsigned ow, unsigned oh) {
    if (!src || !out || !ow || !oh || w < ow || h < oh || ((w | ow) & 1) || w > 4096 || h > 4096) return false;
    if (!stride) stride = w * 2;
    if (stride < w * 2 || size / stride < h) return false;
    unsigned cw = w, ch = h;
    if (w * oh > h * ow) cw = h * ow / oh; else ch = w * oh / ow;
    for (unsigned y = 0; y < oh; ++y) {
        unsigned sy = (h - ch) / 2 + (2*y + 1) * ch / (2*oh);
        const uint8_t *row = src + sy * stride;
        for (unsigned x = 0; x < ow; x += 2) {
            unsigned a = (w - cw) / 2 + (2*x + 1) * cw / (2*ow);
            unsigned b = (w - cw) / 2 + (2*x + 3) * cw / (2*ow);
            unsigned uv = ((a + b) / 2) & ~1u;
            *out++ = row[a*2+1]; *out++ = row[uv*2];
            *out++ = row[b*2+1]; *out++ = row[uv*2+2];
        }
    }
    return true;
}
inline void camera_gray(const uint8_t *src, unsigned w, unsigned h, uint8_t *out, unsigned ow, unsigned oh) {
    if (!ow || !oh || w % ow || h % oh) return;
    const unsigned bw = w / ow, bh = h / oh;
    for (unsigned y = 0; y < h; y += bh)
        for (unsigned x = 0; x < w; x += bw) {
            unsigned sum = 0;
            for (unsigned j = 0; j < bh; ++j)
                for (unsigned i = 0; i < bw; ++i) sum += src[2*((y+j)*w+x+i)];
            *out++ = sum / (bw*bh);
        }
}

inline uint16_t camera_rgb(int y, int u, int v) {
    auto clamp = [](int c) { return c < 0 ? 0 : c > 255 ? 255 : c; };
    y = 298 * (y - 16) + 128;
    u -= 128;
    v -= 128;
    int r = clamp((y + 409*v) >> 8), g = clamp((y - 100*u - 208*v) >> 8), b = clamp((y + 516*u) >> 8);
    return ((r & 248) << 8) | ((g & 252) << 3) | (b >> 3);
}
