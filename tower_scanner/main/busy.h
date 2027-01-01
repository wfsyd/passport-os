// Busy share of a carrier's block, from the scanner's 16 MS/s survey. GPL-3.0.
// tower-compare's Activity (firmware/src/activity.h) on 16 MS/s data. busy.c lists the differences.
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define BUSY_COLUMN_BINS 10                         /* 10 x 31.25 kHz = 312.5 kHz, as tower-compare */
#define BUSY_COLUMNS 51                             /* 512 bins: 51 columns, the last 2 bins unused */
#define BUSY_FFTS_PER_CELL 2                        /* 2 x 512 samples at 16 MS/s: 64 us */
#define BUSY_CELLS_PER_SNAP 15                      /* 30 of the 31 FFTs in one 16380-sample snapshot */
#define BUSY_SNAPS 8
#define BUSY_CELLS (BUSY_SNAPS * BUSY_CELLS_PER_SNAP)
#define BUSY_CODES_SIZE (BUSY_COLUMNS * BUSY_CELLS) /* one byte per column and cell */

/* Fills the cells of snapshot snap (0..BUSY_SNAPS-1) from 16380 raw samples. codes holds
 * BUSY_CODES_SIZE bytes, column-major: codes[column * BUSY_CELLS + cell], in half-dB steps above
 * -110 dBFS. power is scratch for one FFT. */
void busy_add_snapshot(const uint32_t *samples, unsigned snap, uint8_t *codes, uint32_t *power);

/* Power-average over a block's columns (from..to MHz from the tuned frequency) of each column's
 * percentile pct in time, in dBFS. Centre columns are left out. */
float busy_level(const uint8_t *codes, float from_mhz, float to_mhz, float pct);

typedef struct {
  float strength;  /* dB above noise_dbfs, at the 90th percentile; 0 if below it */
  float busy;      /* 0 to 1, or -1 if the block is too weak to tell */
} busy_result_t;

busy_result_t busy_block(const uint8_t *codes, float from_mhz, float to_mhz, float noise_dbfs);

#ifdef __cplusplus
}
#endif
