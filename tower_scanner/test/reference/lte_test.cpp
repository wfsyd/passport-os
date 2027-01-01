// Checks the LTE cell finder on made-up towers: right IDs, no false ones, sensible offsets.
//   c++ -O2 -std=c++17 -Ifirmware/src test/lte_test.cpp firmware/src/lte.cpp -o /tmp/lte_test && /tmp/lte_test
#include <cassert>
#include <cmath>
#include <complex>
#include <cstdio>
#include <random>
#include <vector>
#include "lte.h"
typedef std::complex<double> C;
static std::mt19937 rng(1);
static double gauss() { static std::normal_distribution<double> d; return d(rng); }
static int pick(int n) { return rng() % n; }
static const double FS = 16e6, PI = M_PI;

static std::vector<int> mseq(std::vector<int> taps) {
  std::vector<int> x = {0, 0, 0, 0, 1};
  while (x.size() < 31) { int v = 0, i = x.size() - 5; for (int t : taps) v ^= x[i + t]; x.push_back(v); }
  for (int &v : x) v = 1 - 2 * v;
  return x;
}
static C pss(int id2, int k) {
  int u[] = {25, 29, 34}, n = k < 0 ? k + 31 : k + 30;
  double a = n < 31 ? n * (n + 1) : (n + 1) * (n + 2);
  return std::polar(1.0, -PI * u[id2] * a / 63);
}
static int sss(int id, int half, int k) {
  static auto s = mseq({0, 2}), c = mseq({0, 3}), z = mseq({0, 1, 2, 4});
  int id1 = id / 3, id2 = id % 3, n = k < 0 ? k + 31 : k + 30;
  // 36.211 table 6.11.2.1-1, built row by row rather than by its formula
  static std::vector<std::pair<int, int>> t;
  if (t.empty()) for (int gap = 1; t.size() < 168; gap++) for (int m = 0; m + gap < 31 && t.size() < 168; m++) t.push_back({m, m + gap});
  int m0 = t[id1].first, m1 = t[id1].second, i = n / 2;
  if (n % 2 == 0) return s[(i + (half ? m1 : m0)) % 31] * c[(i + id2) % 31];
  return s[(i + (half ? m0 : m1)) % 31] * c[(i + id2 + 3) % 31] * z[(i + (half ? m1 : m0) % 8) % 31];
}

// Adds 1 ms of a 5 MHz carrier, all its symbols full of data, with the sync pair at `at` seconds
// (or absent, if negative), over a two-path channel.
static void tower(std::vector<C> &out, int id, double rms, double offset, double at) {
  const double T = 1 / 15e3, CP = 4.69e-6, SYM = T + CP;
  double base = at < 0 ? pick(70) * 1e-6 : std::fmod(at, SYM);
  C path = std::polar(0.5, 2 * PI * pick(1000) / 1000.0);
  int half = pick(2);
  double scale = rms / std::sqrt(300.0);
  for (int s = -1; s < 16; s++) {
    double start = base + s * SYM;                          // of the useful part
    int which = at < 0 ? 9 : (int)std::lround((start - at) / SYM);
    std::vector<C> d(301);
    for (int k = -150; k <= 150; k++) {
      if (!k) continue;
      C v((pick(2) * 2 - 1) * M_SQRT1_2, (pick(2) * 2 - 1) * M_SQRT1_2);
      if ((which == 0 || which == -1) && std::abs(k) <= 36) v = std::abs(k) > 31 ? C(0) : which ? C(sss(id, half, k)) : pss(id % 3, k);
      d[k + 150] = v * (1.0 + path * std::polar(1.0, -2 * PI * k * 15e3 * 0.4e-6));
    }
    int a = std::max(0, (int)std::ceil((start - CP) * FS)), b = std::min((int)out.size(), (int)std::ceil((start + T) * FS));
    for (int k = -150; k <= 150; k++) {
      if (!k) continue;
      double w = 2 * PI * (k * 15e3 + offset);
      C ph = std::polar(scale, w * (a / FS) - 2 * PI * k * 15e3 * start) * d[k + 150], turn = std::polar(1.0, w / FS);
      for (int i = a; i < b; i++) { out[i] += ph; ph *= turn; }
    }
  }
}
// The broadcast message, coded as a tower does (36.212 5.3.1), and its 240 symbols for one frame.
static int phich = 0;                                     // added here, for scanner_sim.cpp
static std::vector<C> broadcast(int id, int width, int ports, int frame) {
  std::vector<int> b(24, 0);
  for (int i = 0; i < 3; i++) b[i] = width >> (2 - i) & 1;
  for (int i = 0; i < 3; i++) b[3 + i] = phich >> (2 - i) & 1;
  for (int i = 0; i < 8; i++) b[6 + i] = (frame / 4) >> (7 - i) & 1;
  std::vector<int> r = b;                                 // the check, by long division
  r.resize(40, 0);
  for (int i = 0; i < 24; i++) if (r[i]) for (int k : {0, 4, 11, 16}) r[i + k] ^= 1;
  for (int i = 0; i < 16; i++) b.push_back(r[24 + i] ^ (ports == 1 ? 0 : ports == 2 ? 1 : i & 1));
  std::vector<int> sent;
  static const std::vector<std::vector<int>> delays = {{0, 2, 3, 5, 6}, {0, 1, 2, 3, 6}, {0, 1, 2, 4, 6}};
  for (auto &d : delays) {
    std::vector<int> v(24, -1);
    for (int i = 0; i < 40; i++) { int x = 0; for (int k : d) x ^= b[(i - k + 40) % 40]; v.push_back(x); }
    for (int c = 0; c < 32; c++) {                        // columns in bit-reversed order, odd ones first
      int column = 0;
      for (int k = 0; k < 5; k++) column |= (c >> k & 1) << (4 - k);
      column ^= 1;
      for (int row = 0; row < 2; row++) if (v[row * 32 + column] >= 0) sent.push_back(v[row * 32 + column]);
    }
  }
  std::vector<int> x1(3600, 0), x2(3600, 0);
  x1[0] = 1;
  for (int i = 0; i < 31; i++) x2[i] = id >> i & 1;
  for (int i = 0; i + 31 < 3600; i++) { x1[i + 31] = x1[i + 3] ^ x1[i]; x2[i + 31] = x2[i + 3] ^ x2[i + 2] ^ x2[i + 1] ^ x2[i]; }
  std::vector<C> out;
  for (int i = 0; i < 480; i += 2) {
    auto bit = [&](int k) { int at = 1600 + frame % 4 * 480 + k; return 1 - 2 * (sent[k % 120] ^ x1[at] ^ x2[at]); };
    out.push_back(C(bit(i), bit(i + 1)) * M_SQRT1_2);
  }
  return out;
}
static C reference(int id, int symbol, int m) {           // slot 1; m counts from the middle 72's edge
  static std::vector<int> x1(2000, 0), x2(2000, 0);
  std::fill(x1.begin(), x1.end(), 0);
  std::fill(x2.begin(), x2.end(), 0);
  uint32_t seed = 1024u * (15 + symbol) * (2 * id + 1) + 2 * id + 1;
  x1[0] = 1;
  for (int i = 0; i < 31; i++) x2[i] = seed >> i & 1;
  for (int i = 0; i + 31 < 2000; i++) { x1[i + 31] = x1[i + 3] ^ x1[i]; x2[i + 31] = x2[i + 3] ^ x2[i + 2] ^ x2[i + 1] ^ x2[i]; }
  int at = 1600 + 2 * (104 + m);
  return C(1 - 2 * (x1[at] ^ x2[at]), 1 - 2 * (x1[at + 1] ^ x2[at + 1])) * M_SQRT1_2;
}

// A frame's opening from its SSS on: each antenna port through its own random path.
static void frameStart(std::vector<C> &out, int id, int width, int ports, int frame, double rms, double offset, double at) {
  const double T = 1 / 15e3, CP = 144 / 30.72e6, LONG = 160 / 30.72e6;
  auto q = broadcast(id, width, ports, frame);
  C path[4];
  for (C &p : path) p = std::polar(1.0, 2 * PI * pick(1000) / 1000.0);
  size_t next = 0;
  for (int s = -2; s < 5; s++) {
    double start = s < 0 ? at + (s + 1) * (T + CP) : at + T + LONG + s * (T + CP);
    C d[4][72] = {};
    if (s < 0) for (int k = -31; k <= 31; k++) { if (k) d[0][k < 0 ? k + 36 : k + 35] = s == -1 ? pss(id % 3, k) : C(sss(id, 0, k)); }
    for (int p = 0; p < ports; p++) {
      int v = p < 2 ? (s == 0 ? 3 * p : s == 4 ? 3 - 3 * p : -1) : s == 1 ? (p == 2 ? 3 : 0) : -1;
      if (v >= 0) for (int m = 0; m < 12; m++) d[p][6 * m + (v + id) % 6] = reference(id, s, m);
    }
    if (s >= 0 && s < 4) {
      std::vector<int> ks;
      for (int k = 0; k < 72; k++) if (s > 1 || k % 3 != id % 3) ks.push_back(k);
      for (size_t i = 0; i < ks.size(); i += 2) {
        C a = q[next++], b = q[next++];
        if (ports == 1) { d[0][ks[i]] = a; d[0][ks[i + 1]] = b; continue; }
        int p = ports == 4 ? (next / 2 - 1) % 2 : 0, o = ports == 4 ? p + 2 : 1;
        d[p][ks[i]] = a * M_SQRT1_2; d[p][ks[i + 1]] = b * M_SQRT1_2;
        d[o][ks[i]] = -std::conj(b) * M_SQRT1_2; d[o][ks[i + 1]] = std::conj(a) * M_SQRT1_2;
      }
    }
    int from = std::max(0, (int)std::ceil((start - CP) * FS)), to = std::min((int)out.size(), (int)std::ceil((start + T) * FS));
    for (int k = 0; k < 72; k++) {
      C sum = 0;
      for (int p = 0; p < 4; p++) sum += d[p][k] * path[p];
      int f = k < 36 ? k - 36 : k - 35;
      for (int i = from; i < to; i++) out[i] += rms / std::sqrt(72.0) * sum * std::polar(1.0, 2 * PI * (f * 15e3 * (i / FS - start) + offset * i / FS));
    }
  }
}

static std::vector<uint32_t> digitise(const std::vector<C> &in, double noise, C spike = 0) {
  std::vector<uint32_t> w;
  for (C v : in) {
    v += spike;
    auto q = [&](double x) { return (uint32_t)std::lround(std::fmin(511, std::fmax(-512, x + noise * gauss() * M_SQRT1_2))) & 1023; };
    uint32_t i = q(v.real()), qq = q(v.imag());
    w.push_back(qq | i << 10);
  }
  return w;
}

int main() {
  assert(lteBegin());
  LteCell f[3];
  for (double snr : {20.0, 5.0, 0.0, -3.0, -6.0}) {        // of the whole carrier, over its own width
    int found = 0, wrong = 0, n = 30;
    double worst = 0, level = 0, measured = 0;
    for (int i = 0; i < n; i++) {
      int id = pick(504);
      double offset = 2.5e6, error = (pick(601) - 300) * 100.0, rms = 60;
      std::vector<C> s(LTE_SAMPLES);
      tower(s, id, rms, offset + error, 100e-6 + pick(800) * 1e-6);
      auto w = digitise(s, rms * std::pow(10, -snr / 20) * std::sqrt(16 / 4.5));
      float hint = error + (pick(5001) - 2500);                // half the time, the crystal's error is known
      int c = i % 2 ? lteFind(w.data(), offset, hint, 3900, f) : lteFind(w.data(), offset, 0, 32000, f);
      for (int j = 0; j < c; j++) if (f[j].id == id) { found++; level += f[j].dbfs; measured += f[j].snr; worst = std::fmax(worst, std::fabs(f[j].offsetHz - error)); } else wrong++;
    }
    printf("SNR %3.0f dB: found %d of %d, wrong %d, offset within %.0f Hz, %.1f dBFS, measured %.1f dB\n", snr, found, n, wrong, worst, found ? level / found : 0, found ? measured / found : 0);
    if (snr >= 0) assert(std::fabs(measured / found - 1 - snr) < 2.5);   // the second path adds 1 dB
    if (snr >= 5) assert(found >= n * 0.9);
  }
  for (double spike : {0.0, 30.0, 60.0, 120.0}) {           // a carrier right on the tuned frequency, and the receiver's spike
    int hit = 0;
    for (int i = 0; i < 20; i++) {
      int id = pick(504);
      std::vector<C> s(LTE_SAMPLES);
      tower(s, id, 60, 5e3, 100e-6 + pick(800) * 1e-6);
      auto w = digitise(s, 30, std::polar(spike, pick(628) / 100.0));
      int c = lteFind(w.data(), 0, 5e3, 3900, f);
      for (int j = 0; j < c; j++) hit += f[j].id == id;
    }
    printf("on the tuned frequency, spike %3.0f: found %d of 20\n", spike, hit);
    assert(hit >= 17);
  }
  static const float WIDTHS[6] = {1.4f, 3, 5, 10, 15, 20};
  for (double snr : {12.0, 6.0, 3.0}) {                    // the broadcast, over its own 1.1 MHz
    int right = 0, bad = 0, n = 30;
    for (int i = 0; i < n; i++) {
      int id = pick(504), width = pick(6), ports = 1 << pick(3), frame = pick(1024);
      double error = (pick(401) - 200) * 10.0;
      std::vector<C> s(LTE_SAMPLES);
      frameStart(s, id, width, ports, frame, 40, 1e6 + error, 100e-6 + pick(450) * 1e-6);
      auto w = digitise(s, 40 * std::pow(10, -snr / 20) * std::sqrt(16 / 1.08));
      int c = lteFind(w.data(), 1e6, 0, 3900, f);
      for (int j = 0; j < c; j++) {
        if (!f[j].info.ports) continue;
        bool same = f[j].id == id && f[j].info.mhz == WIDTHS[width] && f[j].info.ports == ports && f[j].info.frame == frame;
        (same ? right : bad)++;
      }
    }
    printf("broadcast at %2.0f dB: read %d of %d, wrong %d\n", snr, right, n, bad);
    assert(!bad);
    if (snr >= 6) assert(right >= n * 0.9);
  }
  for (double snr : {6.0, 3.0}) {                          // the same from a satellite, shifted by its speed
    int right = 0, bad = 0, n = 30;
    double worst = 0;
    for (int i = 0; i < n; i++) {
      int id = pick(504), frame = pick(1024);
      double error = (pick(1101) - 550) * 100.0;
      std::vector<C> s(LTE_SAMPLES);
      frameStart(s, id, 2, 2, frame, 40, 2e6 + error, 100e-6 + pick(450) * 1e-6);
      auto w = digitise(s, 40 * std::pow(10, -snr / 20) * std::sqrt(16 / 1.08));
      int c = lteFind(w.data(), 2e6, 0, 60000, f);
      for (int j = 0; j < c; j++) {
        if (f[j].id != id) { bad++; continue; }
        worst = std::fmax(worst, std::fabs(f[j].offsetHz - error));
        if (f[j].info.ports) (f[j].info.mhz == 5 && f[j].info.ports == 2 && f[j].info.frame == frame ? right : bad)++;
      }
    }
    printf("satellite at %2.0f dB: read %d of %d, wrong %d, shift within %.0f Hz\n", snr, right, n, bad, worst);
    assert(!bad);
    if (snr >= 6) assert(right >= n * 0.9);
  }
  int both = 0, wrong = 0;                                  // two towers, the second 6 dB weaker
  for (int i = 0; i < 20; i++) {
    int a = 3 * pick(168), b = 3 * pick(168) + 1 + pick(2);
    std::vector<C> s(LTE_SAMPLES);
    tower(s, a, 60, 5e3, 200e-6 + pick(300) * 1e-6);
    tower(s, b, 30, 5e3, 200e-6 + pick(600) * 1e-6);
    auto w = digitise(s, 6);
    int c = lteFind(w.data(), 0, 5e3, 8000, f), hit = 0;
    for (int j = 0; j < c; j++) if (f[j].id == a || f[j].id == b) hit++; else wrong++;
    both += hit == 2;
  }
  printf("two towers: both found %d of 20, wrong %d\n", both, wrong);
  int falseOnes = 0, tries = 300;                           // busy carriers with no sync pair, and noise
  for (int i = 0; i < tries / 10; i++) {
    std::vector<C> s(LTE_SAMPLES);
    if (i % 2) tower(s, 0, 60, 0, -1);
    auto w = digitise(s, 20);
    for (int j = 0; j < 10; j++) falseOnes += lteFind(w.data(), (j - 5) * 3e5, 0, 32000, f);
  }
  printf("nothing there: %d false cells in %d looks\n", falseOnes, tries);
  int skyFalse = 0;                                         // and over the wider search
  for (int i = 0; i < 15; i++) {
    std::vector<C> s(LTE_SAMPLES);
    auto w = digitise(s, 20);
    for (int j = 0; j < 10; j++) skyFalse += lteFind(w.data(), (j - 5) * 3e5, 0, 60000, f);
  }
  printf("nothing there, satellite search: %d false cells in 150 looks\n", skyFalse);
  assert(skyFalse <= 2);
  assert(falseOnes <= 3);
}
