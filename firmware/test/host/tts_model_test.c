// Local model files only. Exercise both decoders with partition-sized input.
#include "saanotts_stream.h"
#include "../../agent/components/tts_dict/include/tts_gain.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static unsigned char model[0xa0000], scratch[2 * 1024 * 1024];

static void check(const char *path, int slim) {
    FILE *f = fopen(path, "rb");
    assert(f);
    memset(model, 0xff, sizeof model);
    size_t n = fread(model, 1, sizeof model, f);
    fclose(f);
    saan_weights w;
    assert(saan_weights_open(&w, model, sizeof model) == SAAN_OK);
    float gain = tts_gain(w.base);
    assert(gain == (slim ? 1.63f : 1.0f));
    assert(tts_pcm(1.2f, gain) == 32767 && tts_pcm(-1.2f, gain) == -32768);
    assert(tts_pcm(0.5f, gain) == (slim ? 26705 : 16383));
    saan_arena a;
    saan_stream st;
    int32_t ids[] = {1, 4, 6, 2, 9, 3, 1};
    saan_arena_init(&a, scratch, sizeof scratch);
    assert(saan_stream_init(&st, &w, &a, ids, 7, SAAN_S_V) == SAAN_OK);
    float peak = 0;
    int32_t samples = 0;
    for (;;) {
        const float *p;
        int32_t count;
        assert(saan_stream_pull_ptr(&st, &p, &count) == SAAN_OK);
        if (!count) break;
        samples += count * SAAN_HOP;
        for (int i = 0; i < count * SAAN_HOP; ++i) {
            assert(isfinite(p[i]));
            if (fabsf(p[i]) > peak) peak = fabsf(p[i]);
        }
    }
    assert(peak > 0);
    saan_output out;
    saan_arena_init(&a, scratch, sizeof scratch);
    assert(saan_synthesize(&w, &a, ids, 7, SAAN_S_V, &out) == SAAN_OK);
    assert(out.n_samples == samples);
    for (int i = 0; i < out.n_samples; ++i) assert(isfinite(out.pcm[i]));
    if (slim) {
        assert(saan_weights_open(&w, model, n - 1) != SAAN_OK);
        model[n - 1] ^= 1;
        assert(saan_weights_open(&w, model, sizeof model) != SAAN_OK);
        model[n - 1] ^= 1;
        model[3] = 'S';
        assert(saan_weights_open(&w, model, sizeof model) != SAAN_OK);
    }
    printf("%s OK (%zu bytes)\n", slim ? "N80W" : "SAAN", n);
}

int main(int argc, char **argv) {
    assert(argc == 3);
    check(argv[1], 0);
    check(argv[2], 1);
}
