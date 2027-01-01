// The scanner's eager search: on the simulated cells it must find all 8, and in noise alone it must
// stay near one false cell in 400 looks. Run from the test/ folder.
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdio>
#include <random>
#include "lte.h"

static LteOptions eager() {
  LteOptions o;
  o.eager = true;
  return o;
}
static const LteOptions EAGER = eager();

int main() {
  assert(lteBegin());
  static uint8_t packed[LTE_SAMPLES];
  static uint32_t samples[LTE_SAMPLES];
  struct { int id, ports, blocks, phich, frame, khz, count, area, cell, country, network; } want;
  LteCell found[3];
  int hits = 0;
  FILE *file = fopen("reference/network_samples.bin", "rb");
  assert(file);
  while (fread(&want, sizeof want, 1, file) == 1 && fread(packed, 1, sizeof packed, file) == sizeof packed) {
    for (int i = 0; i < LTE_SAMPLES; i++) {
      int re = ((packed[i] & 15) ^ 8) - 8, im = ((packed[i] >> 4) ^ 8) - 8;
      samples[i] = ((uint32_t)(re * 40) & 1023) << 10 | ((uint32_t)(im * 40) & 1023);
    }
    int n = lteSearch(samples, want.khz * 1000.0f, 0, 8000, found, EAGER);
    for (int i = 0; i < n; i++) hits += found[i].id == want.id;
  }
  fclose(file);
  assert(hits == 8);

  std::mt19937 rng(7);
  for (double level : {3.0, 7.0, 60.0}) {                 // quiet, as on the badge, and loud
    std::normal_distribution<double> noise(0, level);
    int wrong = 0;
    const int looks = 1000;
    for (int look = 0; look < looks; look++) {
      for (uint32_t &w : samples)
        w = ((uint32_t)lround(noise(rng)) & 1023) << 10 | ((uint32_t)lround(noise(rng)) & 1023);
      wrong += lteSearch(samples, 2e6, -50e3, 8000, found, EAGER);
    }
    printf("noise level %2.0f: %d false cells in %d looks\n", level, wrong, looks);
    assert(wrong <= looks / 100);
  }
  return 0;
}
