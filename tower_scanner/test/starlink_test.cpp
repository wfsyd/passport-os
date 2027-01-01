// Checks the Starlink page's levels on made-up signals, and its log of passes.
//   c++ -O2 -std=c++17 -Ifirmware/src -Ifirmware/components/receiver -Ifirmware/components/receiver/include \
//     test/starlink_test.cpp firmware/components/receiver/spectrum.c -o /tmp/starlink_test && /tmp/starlink_test
#undef NDEBUG
#include <cassert>
#include <complex>
#include <cstdio>
#include <random>
#include "receiver.h"
#include "starlink.h"
typedef std::complex<float> C;
static std::mt19937 rng(3);
static std::normal_distribution<float> gauss(0, (float)M_SQRT1_2);

// The mean spectrum of a carrier at mhz, each tone rms strong against noise of 8, beside
// a strong one from 2630.5 up, as Telstra's is. The spike is the receiver's.
static void hear(float mhz, float wide, float rms, float beside, float power[SPECTRUM_BINS]) {
  static uint32_t one[SPECTRUM_BINS], words[SPECTRUM_BINS];
  std::fill(power, power + SPECTRUM_BINS, 0.0f);
  const int LOOKS = 120;
  std::vector<std::pair<float, float>> tones;
  for (float f = -wide / 2; f < wide / 2; f += 0.06f) tones.push_back({mhz + f - STARLINK_MHZ, rms});
  for (float f = 5.5f; f < 15; f += 0.06f) tones.push_back({f, beside});
  for (int l = 0; l < LOOKS; l++) {
    std::vector<C> s(SPECTRUM_BINS, C(20, 10));
    for (auto &t : tones) {
      if (!t.second) continue;
      C ph = std::polar(t.second, (rng() % 6283) / 1000.0f), turn = std::polar(1.0f, 2 * (float)M_PI * t.first / 40);
      for (C &v : s) { v += ph; ph *= turn; }
    }
    auto q = [](float v) { return (uint32_t)lrintf(std::clamp(v, -512.0f, 511.0f)) & 1023; };
    for (unsigned i = 0; i < SPECTRUM_BINS; i++) words[i] = q(s[i].imag() + 8 * gauss(rng)) | q(s[i].real() + 8 * gauss(rng)) << 10;
    spectrum_power(words, !l, one);
    for (unsigned b = 0; b < SPECTRUM_BINS; b++) power[b] += (float)one[b] / LOOKS;
  }
}

int main() {
  static float power[SPECTRUM_BINS];
  hear(2622.5f, 4.5f, 0, 0, power);
  float noise = 0;
  for (int b = 300; b < 400; b++) noise += power[b] / 100;
  noise = spectrum_dbfs(noise);
  auto check = [&](const char *what, float low, float high, float beside, bool first, bool second) {
    // Two carriers at once: noise adds up as power, so hear them apart and sum.
    static float a[SPECTRUM_BINS], b[SPECTRUM_BINS];
    hear(2622.5f, 4.5f, low, beside, a);
    hear(2627.5f, 4.5f, high, beside, b);
    float s0 = starlinkStrength(low ? a : b, noise, 2622500), s1 = starlinkStrength(high ? b : a, noise, 2627500);
    printf("%-24s 2622.5: %4.1f dB  2627.5: %4.1f dB\n", what, s0, s1);
    assert((s0 >= 3) == first && (s1 >= 3) == second);
  };
  check("nothing", 0, 0, 0, false, false);
  check("a strong neighbour", 0, 0, 8, false, false);
  for (float rms : {4.0f, 1.0f, 0.6f}) {
    check("lower carrier only", rms, 0, 8, true, false);
    check("upper carrier only", 0, rms, 8, false, true);
    check("both", rms, rms, 8, true, true);
  }

  StarlinkLog log;
  auto steady = [&](int carrier, float strength, int64_t from, int looks) {
    for (int i = 0; i < looks; i++) log.look(carrier, strength, true, from + i);
    log.look(carrier, 0, false, from + looks);
  };
  for (int t = 0; t < 40; t += 5) steady(t % 2, 12, t, 1 + t % 2);   // bursts leave no trace
  assert(log.passes.empty());
  steady(0, 5, 100, 3);                        // a pass of two cells, and a signal alone
  assert(log.passes.size() == 1 && log.passes[0].id == -1 && log.passes[0].first == 100 && log.passes[0].last == 102);
  log.cell(2622500, 77, 8, 4000, 104);         // names the signal already there
  steady(0, 9, 108, 3);
  assert(log.passes.size() == 1 && log.passes[0].id == 77 && log.passes[0].first == 100 && log.passes[0].last == 110 && log.passes[0].peak == 9);
  log.cell(2622500, 78, 6, -2000, 112);        // another cell, its own entry
  log.cell(2622500, 77, 6, 1000, 113);
  assert(log.passes.size() == 2 && log.passes[0].id == 78 && log.passes[1].last == 113 && log.passes[1].shiftHz == 1000);
  steady(1, 4, 110, 3);                        // the other carrier, its own entry too
  assert(log.passes.size() == 3 && log.passes[0].id == -1 && log.passes[0].khz == 2627500 && log.passes[1].last == 112);
  log.cell(2622500, 77, 6, 0, 400);            // the same cell another day is another pass
  assert(log.passes.size() == 4 && log.passes[0].first == 400);
  for (int i = 0; i < 50; i++) steady(0, 5, 1000 + 100 * i, 3);
  assert(log.passes.size() == StarlinkLog::MOST);
  assert(std::count_if(log.passes.begin(), log.passes.end(), [](const StarlinkPass &p) { return p.id >= 0; }) == 3);   // the decoded ones stay
  puts("log of passes: right");
}
