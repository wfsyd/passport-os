// Power spectrum of a snapshot (integer Q15 FFT, from tower-compare, GPL-3.0). 16 MS/s: 512 bins
// span 16 MHz, 31.25 kHz each, lowest frequency first; the tuned frequency is bin 256.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define SPECTRUM_BINS 512u

void spectrum_power(const uint32_t *samples, bool restart, uint32_t power[SPECTRUM_BINS]);
float spectrum_dbfs(float power);

#ifdef __cplusplus
}
#endif
