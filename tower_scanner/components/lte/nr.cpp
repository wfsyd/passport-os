// Derived from tower-compare (GPL-3.0), firmware/src/nr.cpp. The same search, limits and results on
// integers, as lte.cpp does it, and in 64 KB and not 232: the transforms are 2048 points, taken twice
// to cover the snapshot, and the filtered samples are 16-bit. The working arrays are in the scratch
// bank. The replicas (15 KB) are made on the first use, on the heap.
#include "nr.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include "lte_dsp.h"

// Mixed down and decimated to 3.2 MS/s, which holds the three places 100 kHz apart that sit
// around every multiple of 1.2 MHz (38.104, 5.4.3). Each of those steps is 64 bins.
static constexpr int DECIMATE = 5, TAPS = 60, N = 2048, USED = (LTE_SAMPLES - TAPS) / DECIMATE;
static constexpr float FS = 3.2e6f, SPACING = 15e3f, BIN = FS / N;
static constexpr int SYMBOL = 213, WIDE = 127;           // 66.7 us; subcarriers in each signal
static const float SSS_AFTER = 2 * (2048 + 144) / 30.72f * 3.2f;     // two symbols on
static constexpr int BAND = (int)(64.5f * SPACING / BIN), PLACE = 64, HOP = N - SYMBOL;
static const float PSS_MIN = 0.15f, SSS_MIN = 0.17f;     // set in test/nr_test.cpp
static const float TWO_PI = 2 * (float)M_PI, ONE = 32;   // ONE: a sample's fixed-point scale

struct Small { int16_t re, im; };
static Small *x;                                         // scratch: USED samples
static uint32_t *energy;                                 // scratch: running sum, which may wrap
static Ci *spectrum, *work;                              // scratch
static Small (*replica)[2 * BAND + 1];                   // heap: the middle of each transform, as a share of replicaPeak
static float replicaEnergy, replicaPeak;
static int16_t taps[TAPS];                               // Q15
static int8_t pss[3][WIDE], first[WIDE], second[WIDE];   // the ±1 sequences

// The PSS as sent, sample t of the symbol, 2^21 to one.
static Ci sent(int u, int t) {
  const uint32_t turn = cycles(SPACING / FS) * t;
  uint32_t phase = -64 * turn;
  Ci s = {0, 0};
  for (int n = 0; n < WIDE; n++) {
    const Ci v = oscillator(phase);
    s.re += pss[u][n] * (v.re >> 10);
    s.im += pss[u][n] * (v.im >> 10);
    phase += turn;
  }
  return s;
}

bool nrBegin() {
  if (replica) return true;
  uint8_t *bank = lteScratch();
  if (!bank || !lteBegin()) return false;
  static_assert(2 * N * sizeof(Ci) + USED * sizeof(Small) + (USED + 1) * sizeof(uint32_t) <= LTE_SCRATCH_SIZE, "the 5G finder must fit");
  spectrum = (Ci *)bank;
  work = spectrum + N;
  x = (Small *)(work + N);
  energy = (uint32_t *)(x + USED);
  auto made = (Small (*)[2 * BAND + 1])malloc(3 * sizeof *replica);
  if (!made) return false;

  float sum = 0, tap[TAPS];
  for (int i = 0; i < TAPS; i++) {                        // low pass at 1.3 MHz
    float t = i - (TAPS - 1) / 2.0f, c = 2 * 1.3f / 16;
    tap[i] = sinf((float)M_PI * c * t) / ((float)M_PI * t) * (0.54f - 0.46f * cosf(TWO_PI * i / (TAPS - 1)));
    sum += tap[i];
  }
  for (int i = 0; i < TAPS; i++) taps[i] = (int16_t)lroundf(tap[i] / sum * 32768);

  int p[WIDE] = {0, 1, 1, 0, 1, 1, 1}, a[WIDE] = {1}, b[WIDE] = {1};
  for (int i = 0; i + 7 < WIDE; i++) {
    p[i + 7] = p[i + 4] ^ p[i];
    a[i + 7] = a[i + 4] ^ a[i];
    b[i + 7] = b[i + 1] ^ b[i];
  }
  for (int n = 0; n < WIDE; n++) {
    for (int u = 0; u < 3; u++) pss[u][n] = 1 - 2 * p[(n + 43 * u) % WIDE];
    first[n] = 1 - 2 * a[n];
    second[n] = 1 - 2 * b[n];
  }
  for (int u = 0; u < 3; u++) {
    memset(work, 0, N * sizeof(Ci));
    replicaEnergy = 0;
    for (int t = 0; t < SYMBOL; t++) {
      work[t] = sent(u, t);
      const float re = work[t].re * 0x1p-21f, im = work[t].im * 0x1p-21f;
      replicaEnergy += re * re + im * im;
    }
    lteForward(work);
    for (int k = -BAND; k <= BAND; k++) {                 // a flat top near 213 * 2^21, and nothing over twice that
      const Ci v = work[lteReversed[k & (N - 1)]];
      made[u][k + BAND] = {(int16_t)(v.re >> 15), (int16_t)(v.im >> 15)};
    }
  }
  replicaPeak = 0x1p9f;                                   // 2^15 steps of 2^15, over 2^21
  replica = made;
  return true;
}

static void decimate(const uint32_t *in, float offsetHz) {
  static int16_t ring[TAPS * 2][2];                       // written twice, so a run never wraps
  const uint32_t turn = cycles(-offsetHz / 16e6f);
  uint32_t phase = 0;
  int out = 0, meanI = 0, meanQ = 0;
  for (int i = 0; i < LTE_SAMPLES; i++) {
    meanI += (int32_t)(in[i] << 12) >> 22;
    meanQ += (int32_t)(in[i] << 22) >> 22;
  }
  meanI = meanI * 16 / LTE_SAMPLES;
  meanQ = meanQ * 16 / LTE_SAMPLES;
  for (int i = 0, at = 0, wait = TAPS; i < LTE_SAMPLES && out < USED; i++) {
    int32_t re = ((int32_t)(in[i] << 12) >> 22) * 16 - meanI, im = ((int32_t)(in[i] << 22) >> 22) * 16 - meanQ;
    const Ci o = oscillator(phase), w = {o.re >> 16, o.im >> 16};
    phase += turn;
    ring[at][0] = ring[at + TAPS][0] = (int16_t)((re * w.re - im * w.im) >> 14);
    ring[at][1] = ring[at + TAPS][1] = (int16_t)((re * w.im + im * w.re) >> 14);
    if (++at == TAPS) at = 0;
    if (--wait) continue;
    wait = DECIMATE;
    const int16_t *r = ring[at];
    re = im = 0;
    for (int k = 0; k < TAPS; k++) {
      re += r[2 * k] * taps[k];
      im += r[2 * k + 1] * taps[k];
    }
    x[out++] = {(int16_t)(re >> 15), (int16_t)(im >> 15)};
  }
}

static void subcarriers(float start, float offsetHz, Cf *out) {
  const int from = (int)floorf(start);
  const float late = start - from;
  for (int n = 0; n < WIDE; n++) {
    const float w = ((n - 64) * SPACING + offsetHz) / FS;
    uint32_t phase = cycles(w * late), turn = cycles(w);
    Ci sum = {0, 0};
    for (int t = 0; t < SYMBOL; t++) {
      const Ci v = halfMul({x[from + t].re * 256, x[from + t].im * 256}, oscillator(phase));
      sum.re += v.re;
      sum.im += v.im;
      phase -= turn;
    }
    out[n] = {sum.re * (2 / 256.0f / ONE), sum.im * (2 / 256.0f / ONE)};
  }
}

// As in lte.cpp: the channel hardly changes from one subcarrier to the next, so what jumps is noise.
static float cleanness(const Cf *channel) {
  float total = 0, noise = 0;
  for (int n = 0; n < WIDE; n++) total += power(channel[n]) / WIDE;
  for (int n = 1; n < WIDE - 1; n++) {
    const Cf &a = channel[n - 1], &b = channel[n], &c = channel[n + 1];
    noise += power({a.re - 2 * b.re + c.re, a.im - 2 * b.im + c.im}) / (6 * (WIDE - 2));
  }
  return std::clamp(10 * log10f(std::max(total - noise, 1e-9f) / (noise + 1e-9f)), -10.0f, 30.0f);
}

// The group (0 to 335) whose SSS best fits, given what the PSS says about the channel.
static int matchGroup(int u, const Cf *channel, const Cf *received, float *score) {
  Cf f[WIDE];
  float energyY = 0, energyH = 0, peak = 1e-9f;
  for (int n = 0; n < WIDE; n++) {
    Cf h = {0, 0};                                        // smoothed over 5 subcarriers
    int from = std::max(n - 2, 0), to = std::min(n + 2, WIDE - 1);
    for (int i = from; i <= to; i++) h = {h.re + channel[i].re / (to - from + 1), h.im + channel[i].im / (to - from + 1)};
    f[n] = mulConj(received[n], h);
    peak = std::max({peak, fabsf(f[n].re), fabsf(f[n].im)});
    energyY += power(received[n]);
    energyH += power(h);
  }
  const float scale = (1 << 20) / peak;
  Ci y[WIDE];
  for (int n = 0; n < WIDE; n++) y[n] = {(int32_t)(f[n].re * scale), (int32_t)(f[n].im * scale)};
  int64_t best = 0;
  int group = 0;
  for (int id = 0; id < 336; id++) {
    int a = 15 * (id / 112) + 5 * u, b = id % 112;
    Ci sum = {0, 0};
    for (int n = 0; n < WIDE; n++) {
      int v = first[n + a < WIDE ? n + a : n + a - WIDE] * second[n + b < WIDE ? n + b : n + b - WIDE];
      sum.re += v * y[n].re;
      sum.im += v * y[n].im;
    }
    const int64_t s = (int64_t)sum.re * sum.re + (int64_t)sum.im * sum.im;
    if (s > best) {
      best = s;
      group = id;
    }
  }
  *score = (float)best / (scale * scale) / (energyY * energyH + 1e-9f);
  return group;
}

int nrFind(const uint32_t *samples, unsigned tunedMhz, int fromKhz, int toKhz, float errorPpm, NrCell *found, int max,
           bool (*stop)(void *), void *context) {
  if (!nrBegin()) return 0;
  int count = 0;
  const int tuned = tunedMhz * 1000;
  fromKhz = std::max(fromKhz, tuned - 6800);
  toKhz = std::min(toKhz, tuned + 6800);
  for (int step = (fromKhz - 250 + 1199) / 1200; step * 1200 + 50 <= toKhz && count < max; step++) {
    if (stop && stop(context)) break;
    const int middle = step * 1200 + 150;
    const float error = errorPpm * middle / 1000;
    decimate(samples, (middle - tuned) * 1000.0f + error);

    // The energy of any run is the difference of two sums. Cut so that a symbol's worth fits 32 bits.
    int32_t all = 0;
    for (int i = 0; i < USED; i++) all |= (x[i].re ^ x[i].re >> 15) | (x[i].im ^ x[i].im >> 15);
    const int bits = all ? 32 - __builtin_clz(all) : 0, cut = std::max(0, bits - 11);
    energy[0] = 0;
    uint64_t total = 0;
    for (int i = 0; i < USED; i++) {
      const int32_t re = x[i].re >> cut, im = x[i].im >> cut;
      const uint32_t e = re * re + im * im;
      total += e;
      energy[i + 1] = energy[i] + e;
    }
    const uint32_t quiet = (uint32_t)(total * 3 * SYMBOL / (10 * USED)) + 1;
    auto energyAt = [quiet](int t) { return std::max(energy[t + SYMBOL] - energy[t], quiet); };

    const int last = USED - SYMBOL - (int)ceilf(SSS_AFTER) - 1;
    struct { float ratio; int at, place; } top[3] = {};
    const int up = 18 - bits;                             // leaves room for the 11 bits a transform adds
    for (int begin = 0; begin < last; begin += HOP) {
      for (int i = 0; i < N; i++)
        spectrum[i] = begin + i < USED ? Ci{shifted(x[begin + i].re, up), shifted(x[begin + i].im, up)} : Ci{0, 0};
      lteForward(spectrum);
      const int lift = 19 - bitsOf(spectrum, 0, N);
      for (int i = 0; i < N; i++) spectrum[i] = {shifted(spectrum[i].re, lift), shifted(spectrum[i].im, lift)};
      const int end = std::min(last - begin, HOP);
      for (int u = 0; u < 3; u++)
        for (int s = -1; s <= 1; s++) {
          const int khz = middle + 100 * s;
          if (khz < fromKhz || khz > toKhz) continue;
          memset(work, 0, N * sizeof(Ci));
          for (int k = -BAND; k <= BAND; k++) {
            const int to = lteReversed[(k + PLACE * s) & (N - 1)];
            const Small r = replica[u][k + BAND];
            work[to] = halfMulConj(spectrum[to], {r.re * 65536, r.im * 65536});
          }
          lteInverse(work);
          const int drop = std::max(0, bitsOf(work, 0, end) - 15);
          uint32_t topP = 0, topE = 1;
          int topAt = 0;
          for (int t = 0; t < end; t++) {
            const int32_t re = work[t].re >> drop, im = work[t].im >> drop;
            const uint32_t p = (uint32_t)(re * re) + (uint32_t)(im * im), e = energyAt(begin + t);
            if ((uint64_t)p * topE > (uint64_t)topP * e) topP = p, topE = e, topAt = begin + t;
          }
          // Undo the shifts, the replica's scale, and the halving in halfMulConj.
          const float ratio = ldexpf((float)topP / topE, 2 * (drop - lift - up - cut) + 2) * replicaPeak * replicaPeak;
          if (ratio > top[u].ratio) top[u] = {ratio, topAt, s};
        }
    }

    for (int u = 0; u < 3 && count < max; u++) {
      const float best = top[u].ratio / ((float)N * N * replicaEnergy);
      const int at = top[u].at, place = top[u].place;
      if (best < PSS_MIN) continue;

      // The phase turned between the halves of the symbol refines the carrier offset.
      Cf channel[WIDE], received[WIDE];
      Ci half[2] = {};
      const float coarse = PLACE * BIN * place;
      for (int t = 0; t < SYMBOL - 1; t++) {
        const Ci r = sent(u, t), v = halfMulConj({x[at + t].re * 65536, x[at + t].im * 65536}, r);
        const Ci w = halfMul({v.re * 2, v.im * 2}, turned(-PLACE * place * t));
        Ci &h = half[t >= (SYMBOL - 1) / 2];
        h.re += w.re;
        h.im += w.im;
      }
      const Cf turn = mulConj({(float)half[1].re, (float)half[1].im}, {(float)half[0].re, (float)half[0].im});
      const float off = coarse + atan2f(turn.im, turn.re) / TWO_PI * FS / ((SYMBOL - 1) / 2);
      subcarriers(at, off, channel);
      for (int n = 0; n < WIDE; n++) channel[n] = {channel[n].re * pss[u][n], channel[n].im * pss[u][n]};
      subcarriers(at + SSS_AFTER, off, received);
      float score;
      int group = matchGroup(u, channel, received, &score);
      if (score < SSS_MIN) continue;
      float mean = ldexpf(best * (energy[at + SYMBOL] - energy[at]), 2 * cut) / (ONE * ONE) / SYMBOL;
      NrCell c = {3 * group + u, middle + 100 * place, 10 * log10f(mean + 1e-9f) - 20 * log10f(511), cleanness(channel), off - coarse + error, at / 3.2f};
      // The same signal can show, weaker, from the place next door.
      bool same = false;
      for (int i = 0; i < count; i++)
        if (found[i].id == c.id && fabsf(found[i].at - c.at) < 5) {
          same = true;
          if (c.dbfs > found[i].dbfs) found[i] = c;
        }
      if (!same) found[count++] = c;
    }
  }
  return count;
}
