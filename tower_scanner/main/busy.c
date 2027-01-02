/* GPL-3.0. Busy is tower-compare's Activity::result (firmware/src/activity.h) on this scanner's
 * survey. The thresholds are unchanged: CLEAR 9 dB, NEAR 4 dB, IDLE_SHARE 0.385, FULL_SHARE 0.975.
 *
 * Differences from tower-compare, which it runs at 40 MS/s:
 *  - Columns are 10 FFT bins of 31.25 kHz, 312.5 kHz, the same width as tower-compare's 4 bins of
 *    78.125 kHz. Column c covers -8 MHz + 0.3125 MHz * c, so the block is 51 columns, not 128.
 *  - The DC columns left out are 25 and 26 (bins 250 to 269, 625 kHz), the same width as
 *    tower-compare's two columns of 4 bins either side of DC.
 *  - A cell is 2 FFTs of 512 samples (64 us), as tower-compare's 5 FFTs at 40 MS/s are 64 us.
 *    Each snapshot gives 15 cells; the 8 snapshots give 120 cells, against 24 x 6 = 144.
 *  - A survey is 8 snapshots of 1.02 ms each, spread over about 8 ms at one centre. The cells
 *    are therefore not all from one 5 ms LTE sync period, so a slot that is busy only in part
 *    of the 8 ms is counted by its share of the 120 cells. */
#include "busy.h"
#include <math.h>
#include <string.h>
#include "spectrum.h"

#define COLUMN_MHZ 0.3125f
#define ORIGIN_MHZ 8.0f                  /* bin 0 is 8 MHz below the tuned frequency */
#define DC_FIRST 25
#define DC_LAST 26
#define CLEAR_DB 9.0f
#define NEAR_DB 4.0f
#define IDLE_SHARE 0.385f
#define FULL_SHARE 0.975f
#define LEVEL_OFFSET 110.0f

static float code_dbfs(uint8_t code) { return code / 2.0f - LEVEL_OFFSET; }

static int column_of(float mhz) {
  int c = (int)floorf((mhz + ORIGIN_MHZ) / COLUMN_MHZ + 1e-3f);
  return c < 0 ? 0 : c;
}

/* The percentile of one column over the cells, as tower-compare's percentile(). Insertion sort:
 * 120 bytes, and no library call. */
static float column_percentile(const uint8_t *codes, int c, float pct) {
  uint8_t s[BUSY_CELLS];
  memcpy(s, codes + c * BUSY_CELLS, BUSY_CELLS);
  for (int i = 1; i < BUSY_CELLS; i++) {
    uint8_t v = s[i];
    int j = i - 1;
    while (j >= 0 && s[j] > v) {
      s[j + 1] = s[j];
      j--;
    }
    s[j + 1] = v;
  }
  int k = (int)(pct * BUSY_CELLS);
  if (k > BUSY_CELLS - 1) k = BUSY_CELLS - 1;
  return code_dbfs(s[k]);
}

void busy_add_snapshot(const uint32_t *samples, unsigned snap, uint8_t *codes, uint32_t *power) {
  for (unsigned cell = 0; cell < BUSY_CELLS_PER_SNAP; cell++) {
    float acc[BUSY_COLUMNS];
    memset(acc, 0, sizeof acc);
    for (unsigned f = 0; f < BUSY_FFTS_PER_CELL; f++) {
      unsigned n = cell * BUSY_FFTS_PER_CELL + f;        /* FFT index in the snapshot, 0..29 */
      spectrum_power(samples + n * SPECTRUM_BINS, n == 0, power);
      for (int c = 0; c < BUSY_COLUMNS; c++)
        for (int b = 0; b < BUSY_COLUMN_BINS; b++) acc[c] += (float)power[c * BUSY_COLUMN_BINS + b];
    }
    for (int c = 0; c < BUSY_COLUMNS; c++) {
      float dbfs = spectrum_dbfs(acc[c] / (BUSY_FFTS_PER_CELL * BUSY_COLUMN_BINS));
      int code = (int)lroundf((dbfs + LEVEL_OFFSET) * 2);
      if (code < 0) code = 0;
      if (code > 255) code = 255;
      codes[c * BUSY_CELLS + snap * BUSY_CELLS_PER_SNAP + cell] = (uint8_t)code;
    }
  }
}

float busy_level(const uint8_t *codes, float from_mhz, float to_mhz, float pct) {
  int first = column_of(from_mhz);
  int last = column_of(to_mhz) + 1;
  if (last > BUSY_COLUMNS) last = BUSY_COLUMNS;
  double total = 0;
  int n = 0;
  for (int c = first; c < last; c++) {
    if (c == DC_FIRST || c == DC_LAST) continue;
    total += powf(10.0f, column_percentile(codes, c, pct) / 10.0f);
    n++;
  }
  return n ? 10 * log10f((float)(total / n)) : -LEVEL_OFFSET;
}

busy_result_t busy_block(const uint8_t *codes, float from_mhz, float to_mhz, float noise_dbfs) {
  int first = column_of(from_mhz);
  int last = column_of(to_mhz) + 1;
  if (last > BUSY_COLUMNS) last = BUSY_COLUMNS;
  busy_result_t out = {0, -1};
  float full = busy_level(codes, from_mhz, to_mhz, 0.9f);
  out.strength = full > noise_dbfs ? full - noise_dbfs : 0;

  int used = 0, seen = 0;
  for (int c = first; c < last; c++) {
    if (c == DC_FIRST || c == DC_LAST) continue;
    float top = column_percentile(codes, c, 0.9f);
    if (top < noise_dbfs + CLEAR_DB) continue;          /* cannot tell idle from noise */
    for (int i = 0; i < BUSY_CELLS; i++)
      used += code_dbfs(codes[c * BUSY_CELLS + i]) > top - NEAR_DB;
    seen += BUSY_CELLS;
  }
  int columns = last - first;
  if (seen * 2 < columns * BUSY_CELLS) return out;      /* under half the block is above noise */
  float share = (float)used / seen;
  float busy = (share - IDLE_SHARE) / (FULL_SHARE - IDLE_SHARE);
  out.busy = busy < 0 ? 0 : busy > 1 ? 1 : busy;
  return out;
}
