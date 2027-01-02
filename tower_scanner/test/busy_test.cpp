// Host test for main/busy.c: the 16 MS/s tone mapping, the busy formula on synthetic cell levels
// (the thresholds of activity_test.cpp), the weak-block case, and that the DC columns are left out.
// GPL-3.0.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include "busy.h"
#include "spectrum.h"

static int failures;
#define CHECK(cond, ...)                               \
  do {                                                 \
    if (!(cond)) {                                     \
      std::fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
      std::fprintf(stderr, __VA_ARGS__);               \
      std::fprintf(stderr, "\n");                      \
      failures++;                                      \
    }                                                  \
  } while (0)

// A complex tone at offset_hz from the tuned frequency, as the receiver packs it: I in bits 10-19,
// Q in bits 0-9, both 10-bit signed.
static std::vector<uint32_t> tone_snapshot(double offset_hz, double amp) {
  std::vector<uint32_t> s(16380);
  for (size_t n = 0; n < s.size(); n++) {
    double ph = 2 * M_PI * offset_hz * (double)n / 16e6;
    int I = (int)std::lround(amp * std::cos(ph)), Q = (int)std::lround(amp * std::sin(ph));
    s[n] = ((uint32_t)(I & 0x3FF) << 10) | (uint32_t)(Q & 0x3FF);
  }
  return s;
}

// Column index of the strongest column after a full survey of the tone.
static int peak_column(double offset_hz) {
  static uint8_t codes[BUSY_CODES_SIZE];
  static uint32_t power[SPECTRUM_BINS];
  std::vector<uint32_t> s = tone_snapshot(offset_hz, 200);
  for (unsigned snap = 0; snap < BUSY_SNAPS; snap++) busy_add_snapshot(s.data(), snap, codes, power);
  int best = 0, bestCode = -1;
  for (int c = 0; c < BUSY_COLUMNS; c++) {
    int code = 0;
    for (int i = 0; i < BUSY_CELLS; i++) code += codes[c * BUSY_CELLS + i];
    if (code > bestCode) bestCode = code, best = c;
  }
  return best;
}

// Fills the block: the cells of a fraction p of each column are at top level, the rest at noise.
static void synth(uint8_t *codes, double p, int noiseCode, int topCode, bool spikeDc) {
  for (int c = 0; c < BUSY_COLUMNS; c++)
    for (int i = 0; i < BUSY_CELLS; i++) {
      bool top = (i * 1.0) < p * BUSY_CELLS;            // the first p of the cells, in every column
      codes[c * BUSY_CELLS + i] = (uint8_t)(top ? topCode : noiseCode);
    }
  if (spikeDc)
    for (int i = 0; i < BUSY_CELLS; i++) codes[25 * BUSY_CELLS + i] = codes[26 * BUSY_CELLS + i] = 250;
}

static void test_mapping(void) {
  // Bin 256 is the tuned frequency; column c covers bins 10c..10c+9, so +2 MHz is bin 320, column 32.
  CHECK(peak_column(2e6) == 32, "+2 MHz tone in column 32, got %d", peak_column(2e6));
  CHECK(peak_column(-3e6) == 16, "-3 MHz tone in column 16, got %d", peak_column(-3e6));
  // The spectrum's DC filter removes a tone at DC, so it never wins over a real carrier.
  CHECK(peak_column(0.0) != 32, "a DC tone does not register as a carrier");
}

static void test_busy_formula(void) {
  static uint8_t codes[BUSY_CODES_SIZE];
  const int NOISE = 60, TOP = 200;                 // -80 dBFS and -10 dBFS, 70 dB apart
  double prev = -1;
  for (double p : {0.385, 0.5, 0.7, 0.85, 0.975, 1.0}) {
    synth(codes, p, NOISE, TOP, false);
    busy_result_t r = busy_block(codes, -7.5f, 7.5f, -80.0f);
    double want = std::fmin(1.0, std::fmax(0.0, (p - 0.385) / (0.975 - 0.385)));
    CHECK(std::fabs(r.busy - want) < 0.02, "share %.3f: busy %.3f, want %.3f", p, r.busy, want);
    CHECK(r.busy >= prev, "busy rises with the share (%.3f)", p);
    prev = r.busy;
    CHECK(std::fabs(r.strength - 70.0f) < 0.6f, "strength is top minus noise, got %.2f", r.strength);
  }
}

static void test_weak_and_dc(void) {
  static uint8_t codes[BUSY_CODES_SIZE];
  synth(codes, 1.0, 60, 60, false);                // everything at noise: too weak to tell
  CHECK(busy_block(codes, -7.5f, 7.5f, -80.0f).busy < 0, "a block at noise is too weak (-1)");

  synth(codes, 0.7, 60, 200, false);
  double without = busy_block(codes, -7.5f, 7.5f, -80.0f).busy;
  synth(codes, 0.7, 60, 200, true);                // DC spike in the centre columns only
  double with = busy_block(codes, -7.5f, 7.5f, -80.0f).busy;
  CHECK(std::fabs(with - without) < 1e-9, "the DC columns are left out (%.4f vs %.4f)", with, without);
}

int main() {
  test_mapping();
  test_busy_formula();
  test_weak_and_dc();
  if (failures) {
    std::fprintf(stderr, "busy_test: %d failure(s)\n", failures);
    return 1;
  }
  std::printf("busy_test: all passed\n");
  return 0;
}
