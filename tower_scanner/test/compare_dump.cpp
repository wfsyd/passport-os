// Prints every lteFind result on the simulated snapshots, for diffing two builds (test/Makefile
// runs it against the reference lte.cpp and the scanner's). Also prints the synthetic ramp and
// the empty snapshot, which exercise the PSS/SSS limits.
#include <cstdio>
#include "lte.h"

int main(int argc, char **argv) {
  if (!lteBegin()) return 1;
  FILE *file = fopen(argc > 1 ? argv[1] : "reference/network_samples.bin", "rb");
  if (!file) return 1;
  struct { int id, ports, blocks, phich, frame, khz, count, area, cell, country, network; } want;
  static uint8_t packed[LTE_SAMPLES];
  static uint32_t samples[LTE_SAMPLES];
  int record = 0;
  while (fread(&want, sizeof want, 1, file) == 1 && fread(packed, 1, sizeof packed, file) == sizeof packed) {
    for (int i = 0; i < LTE_SAMPLES; i++) {
      int re = ((packed[i] & 15) ^ 8) - 8, im = ((packed[i] >> 4) ^ 8) - 8;
      samples[i] = ((uint32_t)(re * 40) & 1023) << 10 | ((uint32_t)(im * 40) & 1023);
    }
    LteCell found[3];
    for (int shift = -1; shift <= 1; shift++) {   // the search window, as the scanner uses it
      int n = lteFind(samples, want.khz * 1000.0f, shift * 1000.0f, 8000, found);
      printf("rec %d shift %d n %d\n", record, shift, n);
      for (int i = 0; i < n; i++)
        printf(" id %d dbfs %.5g q %.5g snr %.5g off %.5g at %.5g second %d mhz %.3g ports %d frame %d\n", found[i].id,
               found[i].dbfs, found[i].quality, found[i].snr, found[i].offsetHz, found[i].at, (int)found[i].second,
               found[i].info.mhz, found[i].info.ports, found[i].info.frame);
    }
    record++;
  }
  fclose(file);
  return 0;
}
