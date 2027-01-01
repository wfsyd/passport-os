/* GPL-3.0. Adapted from tower-compare firmware/components/receiver/spectrum.c: the receiver is
 * the scanner's receiver.h, and the FFT is the same integer code. */
#include "spectrum.h"
#include <math.h>
#include "receiver.h"
#include "spectrum_dc.h"
#include "spectrum_fft.h"
#include "spectrum_math.h"

#define N         SPECTRUM_BINS
#define LOG2_HALF 8   // log2(N / 2)
_Static_assert(N == 2u << LOG2_HALF, "LOG2_HALF must match SPECTRUM_BINS");

unsigned spectrum_dc_mode = 1;   // the slow DC tracker, ESP-SDR's default

static int16_t data[2 * N], window[N], twiddles[N];

static unsigned reverse(unsigned v, unsigned bits) {
    unsigned r = 0;
    while (bits--) {
        r = r << 1 | (v & 1);
        v >>= 1;
    }
    return r;
}

static void setup(void) {
    for (unsigned j = 0; j < N; j++) window[j] = lrintf(16383.5f * (1 - cosf(2 * (float)M_PI * j / N)));
    // Bit-reversed, the order ESP-DSP's table has and spectrum_fft_poll() expects.
    for (unsigned j = 0; j < N / 2; j++) {
        float a = 2 * (float)M_PI * reverse(j, LOG2_HALF) / N;
        twiddles[2 * j] = lrintf(32767 * cosf(a));
        twiddles[2 * j + 1] = lrintf(32767 * sinf(a));
    }
}

static void no_poll(void *context) { (void)context; }

void spectrum_power(const uint32_t *samples, bool restart, uint32_t power[N]) {
    static bool ready;
    static spectrum_dc_t dc;
    if (!ready) {
        setup();
        ready = true;
    }
    if (restart) dc.ready = false;
    for (unsigned j = 0; j < N; j++) {
        data[2 * j] = spectrum_sat16((receiver_i(samples[j]) * window[j]) >> 9);
        data[2 * j + 1] = spectrum_sat16((receiver_q(samples[j]) * window[j]) >> 9);
    }
    spectrum_fft_poll(data, N, twiddles, no_poll, 0);
    spectrum_dc_apply(&dc, data, N);
    for (unsigned j = 0; j < N; j++) {
        unsigned bin = reverse(j, LOG2_HALF + 1);
        power[bin ^ (N / 2)] = spectrum_complex_power(data[2 * j], data[2 * j + 1]);
    }
}

float spectrum_dbfs(float power) {
    // A full-scale tone comes out of the Hann window at half amplitude.
    return 10 * log10f(power > 0.1f ? power : 0.1f) - 20 * log10f(16383.5f);
}
