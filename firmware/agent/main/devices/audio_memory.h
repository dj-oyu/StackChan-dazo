// CoreS3 と Mosaico。arenaOneOwner に従い、聞く間と喋る間で同じ PSRAM を使う。
#pragma once
#include <atomic>
#include <stdint.h>

union AudioMemory {
    struct Output { int16_t pcm[1 << 19]; } output;
    struct Input {
        int16_t ring[4 * 16000], record[10 * 16000 + 320];
        uint8_t opus[65536], body[65536 + 2 * 502];
        uint32_t offsets[503];
    } input;
};
static_assert(sizeof(AudioMemory) == 1024 * 1024);

// 通常の切替は mode が直列化する。シリアルの試験も同じ排他に従う。
// 読むタスクが最後の書き込みを終えた後、文字起こしの送信も終わってから解放する。
class AudioGate {
    std::atomic_flag busy = ATOMIC_FLAG_INIT;
    enum State { Idle, Reading, Stopping };
    std::atomic<State> reader{Idle};
public:
    bool take() { return !busy.test_and_set(); }
    void release() { if (idle()) busy.clear(); }
    void start() { reader = Reading; }
    void stop() { reader = Stopping; }
    bool reading() const { return reader == Reading; }
    void drained() { reader = Idle; }
    bool idle() const { return reader == Idle; }
};
extern AudioMemory audio_memory;
extern AudioGate audio_gate;
