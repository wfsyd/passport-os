// Finds the cells in the 8 simulated snapshots (network_samples.bin) and checks that the cell ID
// simulated with each one comes out, as network_test.cpp does. Run from the test/ folder.
//   c++ -O2 -std=c++17 -I../components/lte network_cells.cpp ../components/lte/lte.cpp -o network_cells
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include "lte.h"

int main(int argc, char **argv) {
  assert(lteBegin());
  const char *path = argc > 1 ? argv[1] : "reference/network_samples.bin";
  FILE *file = fopen(path, "rb");
  if (!file) { printf("cannot open %s\n", path); return 1; }
  struct { int id, ports, blocks, phich, frame, khz, count, area, cell, country, network; } want;
  static uint8_t packed[LTE_SAMPLES];
  static uint32_t samples[LTE_SAMPLES];
  int tests = 0, hits = 0;
  while (fread(&want, sizeof want, 1, file) == 1) {
    assert(fread(packed, 1, sizeof packed, file) == sizeof packed);
    for (int i = 0; i < LTE_SAMPLES; i++) {
      int re = ((packed[i] & 15) ^ 8) - 8, im = ((packed[i] >> 4) ^ 8) - 8;
      samples[i] = ((uint32_t)(re * 40) & 1023) << 10 | ((uint32_t)(im * 40) & 1023);
    }
    LteCell found[3];
    int n = lteFind(samples, want.khz * 1000.0f, 0, 8000, found);
    bool hit = false;
    for (int i = 0; i < n; i++) hit |= found[i].id == want.id;
    printf("record %d: id %d khz %d found %d hit %d\n", tests, want.id, want.khz, n, (int)hit);
    for (int i = 0; i < n; i++)
      printf("  id %d dbfs %.3f snr %.3f offset %.1f second %d\n", found[i].id, found[i].dbfs, found[i].snr,
             found[i].offsetHz, (int)found[i].second);
    hits += hit;
    tests++;
  }
  fclose(file);
  printf("%d of %d simulated cells found\n", hits, tests);
  assert(tests == 8);
  assert(hits >= 7);
  return 0;
}
