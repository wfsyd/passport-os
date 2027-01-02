// Checks tuned.h on made-up spectra: a crystal line that moves with the tuning, one that does not, and
// none, each with and without a tower over it. Run from the test/ folder.
#undef NDEBUG
#include <cassert>
#include <complex>
#include <cstdio>
#include <random>
#include "receiver.h"
#include "tuned.h"
typedef std::complex<float> C;
static std::mt19937 rng(5);
static std::normal_distribution<float> gauss(0, (float)M_SQRT1_2);

// The mean spectrum with a line at mhz from the middle, rms strong against noise of 8, and a flat tower.
static void hear(float mhz, float rms, float tower, float mean[SPECTRUM_BINS]) {
  static uint32_t one[SPECTRUM_BINS], words[SPECTRUM_BINS];
  std::fill(mean, mean + SPECTRUM_BINS, 0.0f);
  for (int l = 0; l < 124; l++) {
    const float start = (rng() % 6283) / 1000.0f;
    for (unsigned i = 0; i < SPECTRUM_BINS; i++) {
      C v = C(20, 10) + std::polar(rms, start + 2 * (float)M_PI * mhz / 16 * i) + (8 + tower) * C(gauss(rng), gauss(rng));
      auto q = [](float x) { return (uint32_t)lrintf(std::clamp(x, -512.0f, 511.0f)) & 1023; };
      words[i] = q(v.imag()) | q(v.real()) << 10;
    }
    spectrum_power(words, !l, one);
    for (unsigned b = 0; b < SPECTRUM_BINS; b++) mean[b] += one[b] / 124.0f;
  }
}

int main() {
  static float near[SPECTRUM_BINS], far[SPECTRUM_BINS];
  for (int side : {1, -1})
    for (float tower : {0.0f, 8.0f}) {
      int moved = 0, stuck = 0, none = 0;
      for (int t = 0; t < 20; t++) {
        hear(-4.01f * side, 2, tower, near);
        hear(-6.01f * side, 2, tower, far);
        moved += tunedMoved(near, far, side);
        hear(-4.01f * side, 2, tower, far);
        stuck += tunedMoved(near, far, side);
        hear(0, 0, tower, near);
        hear(0, 0, tower, far);
        none += tunedMoved(near, far, side);
      }
      printf("side %+d, tower %g: %d of 20 moved, %d stuck, %d from nothing\n", side, tower, moved, stuck, none);
      assert(moved == 20 && !stuck && !none);
    }
  int line;
  assert(tunedLineFor(1805, 1820, &line) == 1 && line == 1800);
  assert(tunedLineFor(758, 768, &line) == 1 && line == 760);
  assert(tunedLineFor(935, 960, &line) == -1 && line == 960);
  assert(tunedLineFor(788, 803, &line) == -1 && line == 800);
  puts("tuned: right");
}
