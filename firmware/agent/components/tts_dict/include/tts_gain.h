#pragma once
#include <stdint.h>
#include <string.h>

// 検証済みのモデルだけを渡す。412 文で測った RMS 差の中央値 −4.26 dB を補う。
static inline float tts_gain(const uint8_t *model) {
    return memcmp(model, "N80W", 4) == 0 ? 1.63f : 1.0f;
}

static inline int16_t tts_pcm(float sample, float gain) {
    float v = sample * gain * 32767.0f;
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}
