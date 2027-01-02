// Checks the 5G cell finder on made-up towers: right IDs at the right place, and no false ones.
//   c++ -O2 -std=c++17 -I../components/lte nr_test.cpp ../components/lte/nr.cpp ../components/lte/lte.cpp -o /tmp/nr_test && /tmp/nr_test
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <complex>
#include <cstdio>
#include <random>
#include <vector>
#include "nr.h"
typedef std::complex<double> C;
static std::mt19937 rng(4);
static double gauss() { static std::normal_distribution<double> d; return d(rng); }
static int pick(int n) { return rng() % n; }
static const double FS = 16e6, T = 1 / 15e3, CP = 144 / 30.72e6;

// 38.211 7.4.2.2 and 7.4.2.3
static std::vector<int> sequence(std::vector<int> x, int tap) {
  while (x.size() < 127) x.push_back(x[x.size() - 7 + tap] ^ x[x.size() - 7]);
  return x;
}
static int pss(int id, int n) { static auto x = sequence({0, 1, 1, 0, 1, 1, 1}, 4); return 1 - 2 * x[(n + 43 * (id % 3)) % 127]; }
static int sss(int id, int n) {
  static auto a = sequence({1, 0, 0, 0, 0, 0, 0}, 4), b = sequence({1, 0, 0, 0, 0, 0, 0}, 1);
  int one = id / 3, two = id % 3;
  return (1 - 2 * a[(n + 15 * (one / 112) + 5 * two) % 127]) * (1 - 2 * b[(n + one % 112) % 127]);
}

// 1 ms of data over 5 MHz around offset, with the sync signals in the middle from `at`, or none if negative.
static void tower(std::vector<C> &out, int id, double rms, double offset, double at) {
  C path = std::polar(0.5, 2 * M_PI * pick(1000) / 1000.0);
  double first = std::fmod(at < 0 ? pick(70) * 1e-6 : at, T + CP);
  int sync = at < 0 ? -9 : (int)std::lround((at - first) / (T + CP));
  for (int s = -1; s < 15; s++) {
    double start = first + s * (T + CP);
    int from = std::max(0, (int)std::ceil((start - CP) * FS)), to = std::min((int)out.size(), (int)std::ceil((start + T) * FS));
    for (int k = -150; k <= 150; k++) {
      C v = C(pick(2) * 2 - 1, pick(2) * 2 - 1) * M_SQRT1_2;
      if ((s == sync || s == sync + 2) && k >= -72 && k < 72) v = k < -64 || k > 62 ? 0 : s == sync ? pss(id, k + 64) : sss(id, k + 64);
      v *= rms / std::sqrt(301.0) * (1.0 + path * std::polar(1.0, -2 * M_PI * k * 15e3 * 0.4e-6));
      if (s == sync + 2) v *= std::polar(1.0, 1.0);        // towers turn each symbol by a fixed angle
      C turn = std::polar(1.0, 2 * M_PI * (k * 15e3 + offset) / FS), ph = v * std::polar(1.0, 2 * M_PI * (k * 15e3 * (from / FS - start) + offset * from / FS));
      for (int i = from; i < to; i++) { out[i] += ph; ph *= turn; }
    }
  }
}
static std::vector<uint32_t> digitise(const std::vector<C> &in, double noise) {
  std::vector<uint32_t> w;
  auto q = [](double x) { return (uint32_t)std::lround(std::fmin(511, std::fmax(-512, x))) & 1023; };
  for (C v : in) w.push_back(q(v.imag() + noise * gauss()) | q(v.real() + noise * gauss()) << 10);
  return w;
}

int main() {
  assert(nrBegin());
  NrCell f[6];
  for (double snr : {20.0, 5.0, 0.0, -3.0}) {              // of the whole carrier, over its own width
    int found = 0, wrong = 0, n = 25;
    for (int i = 0; i < n; i++) {
      int id = pick(1008), khz = (1779 + pick(10)) * 1200 + 50 + 100 * pick(3), tuned = khz / 1000 + pick(11) - 5;
      double ppm = pick(200) / 10.0 - 10;
      std::vector<C> s(LTE_SAMPLES);
      tower(s, id, 60, (khz - tuned * 1000) * 1e3 + ppm * khz / 1000, 60e-6 + pick(700) * 1e-6);
      auto w = digitise(s, 60 * std::pow(10, -snr / 20) * std::sqrt(16 / 4.5 / 2));
      int c = nrFind(w.data(), tuned, 2110000, 2170000, ppm, f, 6);
      for (int j = 0; j < c; j++) (f[j].id == id && f[j].khz == khz ? found : wrong)++;
    }
    printf("SNR %3.0f dB: found %d of %d, wrong %d\n", snr, found, n, wrong);
    assert(!wrong);
    if (snr >= 5) assert(found >= n * 0.9);
  }
  int wrong = 0;
  for (int i = 0; i < 60; i++) {                           // a busy carrier without them, and noise
    std::vector<C> s(LTE_SAMPLES);
    if (i % 2) tower(s, 0, 60, 0, -1);
    wrong += nrFind(digitise(s, 20).data(), 2140, 2110000, 2170000, 0, f, 6);
  }
  printf("nothing there: %d false cells\n", wrong);
  assert(!wrong);
}
