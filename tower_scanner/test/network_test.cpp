// Checks that network codes are read from made-up towers: 3 to 20 MHz wide, with 1, 2 and 4
// antennas, one shared by two carriers, and one snapshot from a frame without the message.
//   c++ -O2 -std=c++17 -I../components/lte network_test.cpp ../components/lte/network.cpp ../components/lte/lte.cpp -o /tmp/network_test && /tmp/network_test
//
// network_samples.bin holds the snapshots: 11 numbers saying what is in it, then 16380 bytes, I in
// the low four bits and Q in the high. They were made by a program apart from this decoder, built on the
// sample maker in https://github.com/Keven-Crick/esp32-space-observatory. None is from a real tower.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include "network.h"

int main() {
  assert(lteBegin() && networkBegin());
  FILE *file = fopen("reference/network_samples.bin", "rb");
  assert(file);                              // run it from the test folder
  struct { int id, ports, blocks, phich, frame, khz, count, area, cell, country, network; } want;
  static uint8_t packed[LTE_SAMPLES];
  static uint32_t samples[LTE_SAMPLES];
  int tests = 0;
  while (fread(&want, sizeof want, 1, file) == 1) {
    assert(fread(packed, 1, sizeof packed, file) == sizeof packed);
    for (int i = 0; i < LTE_SAMPLES; i++) {
      int re = ((packed[i] & 15) ^ 8) - 8, im = ((packed[i] >> 4) ^ 8) - 8;
      samples[i] = ((uint32_t)(re * 40) & 1023) << 10 | ((uint32_t)(im * 40) & 1023);
    }
    LteCell found[3];
    NetworkInfo net = {};
    int n = lteFind(samples, want.khz * 1000.0f, 0, 8000, found);
    for (int i = 0; i < n; i++) {
      if (found[i].id != want.id) continue;
      float mhz = want.blocks == 15 ? 3 : want.blocks / 5.0f;
      found[i].info = {mhz, want.ports, want.frame, 0, want.phich};
      networkRead(samples, want.khz * 1000.0f, found[i], &net);
    }
    printf("%3d blocks, %d antennas: ", want.blocks, want.ports);
    for (int i = 0; i < net.count; i++) printf("%d-%0*d ", net.code[i].country, net.code[i].digits, net.code[i].network);
    printf(net.count ? "area %d, cell %u\n" : "nothing\n", net.area, (unsigned)net.cell);
    assert(net.count == want.count);
    if (net.count) assert(net.area == want.area && (int)net.cell == want.cell && net.code[0].country == want.country && net.code[0].network == want.network);
    tests++;
  }
  assert(tests == 8);
}
