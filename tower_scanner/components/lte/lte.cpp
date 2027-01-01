// Derived from tower-compare (GPL-3.0), firmware/src/lte.cpp. The same search, limits and results,
// rewritten for the scanner:
//  - Everything up to a likely cell, and the sums after it, is integer: the ESP32-C3 has no
//    floating-point unit, and in software floats one look took 1.5 s. Samples are kept with 8
//    fraction bits, tables are Q31, and a product keeps its top 32 bits (one mulh instruction).
//  - x, spectrum, work and the energy table (56 KB) live in the scratch bank 0x3fca0000, which the
//    capture engine owns between snapshots. Their contents are lost at every capture.
//  - twiddles, the bit-reversal table and the PSS replicas are const tables (lte_tables.h, from
//    scripts/gen_lte_tables.py). The twiddles are copied to RAM if there is room.
//  - lteFindPolled() asks the caller between steps, so buttons are read during a long search.
#include "lte.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include "lte_tables.h"

// The snapshot is mixed down and decimated to 2 MS/s, which holds the 62 subcarriers used.
static constexpr int DECIMATE = 8, TAPS = 64, N = 2048, LOG2N = 11, USED = (LTE_SAMPLES - TAPS) / DECIMATE;
static constexpr float FS = 2e6f, SPACING = 15e3f, BIN = FS / N;
static constexpr int SYMBOL = 133;                            // 66.7 us
static const float SSS_BEFORE = (2048 + 144) / 30.72f * 2; // the symbol before, with its prefix
static constexpr int BAND = (int)(32.5f * SPACING / BIN);     // bins either side of the centre
static const float PSS_MIN = 0.16f, SSS_MIN = 0.18f;      // set in test/reference/lte_test.cpp
static const float PSS_EAGER = 0.13f, SSS_EAGER = 0.15f;  // see lteFindPolled
static constexpr float TWO_PI = 2 * (float)M_PI;
static_assert(BAND == LTE_TABLE_BAND, "regenerate lte_tables.h");

struct Cf { float re, im; };
static inline Cf mul(Cf a, Cf b) { return {a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re}; }
static inline Cf mulConj(Cf a, Cf b) { return {a.re * b.re + a.im * b.im, a.im * b.re - a.re * b.im}; }
static inline float power(Cf a) { return a.re * a.re + a.im * a.im; }
static inline Cf unit(float angle) { return {cosf(angle), sinf(angle)}; }

struct Ci { int32_t re, im; };
static inline int32_t mulh(int32_t a, int32_t b) { return (int32_t)((int64_t)a * b >> 32); }   // a * b(Q31) / 2
static inline Ci halfMul(Ci a, Ci b) { return {mulh(a.re, b.re) - mulh(a.im, b.im), mulh(a.re, b.im) + mulh(a.im, b.re)}; }
static inline Ci halfMulConj(Ci a, Ci b) { return {mulh(a.re, b.re) + mulh(a.im, b.im), mulh(a.im, b.re) - mulh(a.re, b.im)}; }
static const Ci *twiddles = (const Ci *)LTE_TWIDDLE;      // half a turn in 1024 steps
static inline Ci turned(uint32_t step) {                  // exp(j 2 pi step / 2048)
  Ci t = twiddles[step & (N / 2 - 1)];
  return step & (N / 2) ? Ci{-t.re, -t.im} : t;
}
static inline Ci oscillator(uint32_t phase) { return turned((phase + (1u << 20)) >> 21); }     // phase: 2^32 is a turn
static uint32_t cycles(float turnsPerStep) { return (uint32_t)(int64_t)(turnsPerStep * 4294967296.0f); }
static const float ONE = 256;                             // a sample's fixed-point scale

#ifdef ESP_PLATFORM
// The capture bank's lower half. Nothing else may live here (receiver.c reserves it).
#define LTE_SCRATCH_ADDR ((uint8_t *)0x3fca0000)
#endif

static Ci *x, *spectrum, *work;                           // scratch
static uint32_t *energy;                                  // scratch: of the symbol from each sample on
static int16_t taps[TAPS];                                // Q15
static Cf pss[3][62];                                     // by subcarrier
static int8_t sssM[62], sssC[93], sssZ[62];               // the ±1 sequences behind the SSS, repeated


// Natural order in, bit-reversed out; and back. Neither scales.
static void forward(Ci *d) {
  for (int half = N / 2, step = 1; half; half /= 2, step *= 2)
    for (int g = 0; g < N; g += 2 * half) {
      Ci *p = d + g, *q = p + half;
      for (int i = 0; i < half; i++) {
        Ci a = p[i], b = q[i], t = halfMulConj({a.re - b.re, a.im - b.im}, twiddles[i * step]);
        p[i] = {a.re + b.re, a.im + b.im};
        q[i] = {t.re * 2, t.im * 2};
      }
    }
}
static void inverse(Ci *d) {
  for (int half = 1, step = N / 2; half < N; half *= 2, step /= 2)
    for (int g = 0; g < N; g += 2 * half) {
      Ci *p = d + g, *q = p + half;
      for (int i = 0; i < half; i++) {
        Ci a = p[i], b = halfMul(q[i], twiddles[i * step]);
        b = {b.re * 2, b.im * 2};
        p[i] = {a.re + b.re, a.im + b.im};
        q[i] = {a.re - b.re, a.im - b.im};
      }
    }
}

// How many bits the largest part of d[from..to] needs, without its sign.
static int bitsOf(const Ci *d, int from, int to) {
  uint32_t all = 0;
  for (int i = from; i < to; i++) all |= (uint32_t)(d[i].re ^ d[i].re >> 31) | (uint32_t)(d[i].im ^ d[i].im >> 31);
  return all ? 32 - __builtin_clz(all) : 0;
}
static inline int32_t shifted(int32_t v, int left) { return left >= 0 ? v << left : v >> -left; }

static void sequence(int8_t *out, int length, int tapMask) {   // x(i+5) = sum of the tapped x(i+k) mod 2
  int s[31] = {0, 0, 0, 0, 1};
  for (int i = 0; i + 5 < 31; i++) {
    s[i + 5] = 0;
    for (int k = 0; k < 5; k++) if (tapMask >> k & 1) s[i + 5] ^= s[i + k];
  }
  for (int i = 0; i < length; i++) out[i] = 1 - 2 * s[i % 31];
}

bool lteBegin() {
  if (x) return true;
#ifdef ESP_PLATFORM
  uint8_t *scratch = LTE_SCRATCH_ADDR;
#else
  const size_t bytes = 3 * N * sizeof(Ci) + N * sizeof(uint32_t);
  uint8_t *scratch = (uint8_t *)malloc(bytes);
  if (!scratch) return false;
#endif
  if (void *ram = malloc(sizeof LTE_TWIDDLE)) twiddles = (const Ci *)memcpy(ram, LTE_TWIDDLE, sizeof LTE_TWIDDLE);
  x = (Ci *)scratch;
  spectrum = x + N;
  work = spectrum + N;
  energy = (uint32_t *)(work + N);

  float sum = 0, tap[TAPS];
  for (int i = 0; i < TAPS; i++) {                        // low pass at 0.95 MHz
    float t = i - (TAPS - 1) / 2.0f, c = 2 * 0.95f / 16;
    tap[i] = sinf((float)M_PI * c * t) / ((float)M_PI * t) * (0.54f - 0.46f * cosf(TWO_PI * i / (TAPS - 1)));
    sum += tap[i];
  }
  for (int i = 0; i < TAPS; i++) taps[i] = (int16_t)lroundf(tap[i] / sum * 32768);

  static const int roots[3] = {25, 29, 34};
  for (int u = 0; u < 3; u++)
    for (int n = 0; n < 62; n++) {
      int m = n < 31 ? n * (n + 1) : (n + 1) * (n + 2);
      pss[u][n] = unit(-(float)M_PI * ((roots[u] * m) % 126) / 63);
    }
  sequence(sssM, 62, 0b00101);
  sequence(sssC, 93, 0b01001);
  sequence(sssZ, 62, 0b10111);
  return true;
}

// Mixes offsetHz down to zero, filters and decimates into x[].
static void decimate(const uint32_t *in, float offsetHz) {
  static int16_t ring[TAPS * 2][2];                       // written twice, so a run never wraps
  const uint32_t turn = cycles(-offsetHz / 16e6f);
  uint32_t phase = 0;
  int out = 0, meanI = 0, meanQ = 0;                      // the receiver's own spike, at the tuned frequency
  for (int i = 0; i < LTE_SAMPLES; i++) {
    meanI += (int32_t)(in[i] << 12) >> 22;
    meanQ += (int32_t)(in[i] << 22) >> 22;
  }
  meanI = meanI * 16 / LTE_SAMPLES;
  meanQ = meanQ * 16 / LTE_SAMPLES;
  for (int i = 0; i < LTE_SAMPLES && out < USED; i++) {
    int32_t re = ((int32_t)(in[i] << 12) >> 22) * 16 - meanI, im = ((int32_t)(in[i] << 22) >> 22) * 16 - meanQ;
    Ci w = oscillator(phase);
    w = {w.re >> 16, w.im >> 16};
    phase += turn;
    int at = i % TAPS;
    ring[at][0] = ring[at + TAPS][0] = (int16_t)((re * w.re - im * w.im) >> 14);   // 32 times a sample
    ring[at][1] = ring[at + TAPS][1] = (int16_t)((re * w.im + im * w.re) >> 14);
    if (i < TAPS - 1 || (i - TAPS + 1) % DECIMATE) continue;
    const int16_t *r = ring[at + 1];
    re = im = 0;
    for (int k = 0; k < TAPS; k++) {
      re += r[2 * k] * taps[k];
      im += r[2 * k + 1] * taps[k];
    }
    x[out++] = {re >> 12, im >> 12};                      // ONE times a sample
  }
  while (out < N) x[out++] = {0, 0};
}

// The middle count subcarriers of the symbol starting at start, which may fall between samples.
static void subcarriers(float start, float errorHz, int count, Cf *out) {
  int first = (int)floorf(start);
  float late = start - first;
  for (int n = 0; n < count; n++) {
    int k = n - count / 2;
    float w = ((k < 0 ? k : k + 1) * SPACING + errorHz) / FS;
    uint32_t phase = cycles(w * late), turn = cycles(w);
    Ci sum = {0, 0};
    for (int t = 0; t < SYMBOL; t++) {
      Ci v = halfMul(x[first + t], oscillator(phase));
      sum.re += v.re;
      sum.im += v.im;
      phase -= turn;
    }
    out[n] = {sum.re * (2 / ONE), sum.im * (2 / ONE)};
  }
}

// How far the cell stands above noise and other towers, in dB. The PSS is known, so dividing it out
// leaves the channel, which hardly changes from one subcarrier to the next. What jumps about is noise.
static float cleanness(const Cf channel[62]) {
  float total = 0, noise = 0;
  for (int n = 0; n < 62; n++) total += power(channel[n]) / 62;
  for (int n = 1; n < 61; n++) {
    const Cf &a = channel[n - 1], &b = channel[n], &c = channel[n + 1];
    noise += power({a.re - 2 * b.re + c.re, a.im - 2 * b.im + c.im}) / (6 * 60);
  }
  return std::clamp(10 * log10f(std::max(total - noise, 1e-9f) / (noise + 1e-9f)), -10.0f, 30.0f);
}

// The cell group (0 to 167) whose SSS best fits, given what the PSS says about the channel.
static int matchGroup(int u, const Cf *channel, const Cf *received, float *score, bool *second) {
  Cf f[62];
  float energyY = 0, energyH = 0, peak = 1e-9f;
  for (int n = 0; n < 62; n++) {
    f[n] = mulConj(received[n], channel[n]);
    energyY += power(received[n]);
    energyH += power(channel[n]);
    peak = std::max({peak, fabsf(f[n].re), fabsf(f[n].im)});
  }
  const float scale = (1 << 20) / peak;
  Ci y[62];
  for (int n = 0; n < 62; n++) y[n] = {(int32_t)(f[n].re * scale), (int32_t)(f[n].im * scale)};
  int64_t best = 0;
  int group = 0;
  for (int id = 0; id < 168; id++) {
    int q1 = id / 30, q = (id + q1 * (q1 + 1) / 2) / 30, mm = id + q * (q + 1) / 2;
    int m0 = mm % 31, m1 = (m0 + mm / 31 + 1) % 31;
    for (int half = 0; half < 2; half++) {                // the two in a 10 ms frame differ
      int a = half ? m1 : m0, b = half ? m0 : m1;
      const int8_t *ma = sssM + a, *mb = sssM + b, *ce = sssC + u, *co = sssC + u + 3, *z = sssZ + a % 8;
      Ci sum = {0, 0};
      for (int n = 0; n < 31; n++) {
        int even = ma[n] * ce[n], odd = mb[n] * co[n] * z[n];
        sum.re += even * y[2 * n].re + odd * y[2 * n + 1].re;
        sum.im += even * y[2 * n].im + odd * y[2 * n + 1].im;
      }
      int64_t s = (int64_t)sum.re * sum.re + (int64_t)sum.im * sum.im;
      if (s > best) {
        best = s;
        group = id;
        *second = half;
      }
    }
  }
  *score = (float)best / (scale * scale) / (energyY * energyH + 1e-9f);
  return group;
}

// ---- the broadcast --------------------------------------------------------------------------
// The first message a phone reads (3GPP 36.211 6.6, 36.212 5.3.1): four symbols straight after
// the PSS that opens each 10 ms frame, on the middle 72 subcarriers. 40 bits, 16 of them a check.
static const int WIDE = 72;

// The length 31 Gold sequence's bits from to from + n, as +1 for 0 and -1 for 1.
static void gold(uint32_t seed, int from, int n, int8_t *out) {
  uint32_t a = 1, b = seed;
  for (int i = 0; i < 1600 + from + n; i++) {
    if (i >= 1600 + from) out[i - 1600 - from] = (a ^ b) & 1 ? -1 : 1;
    a |= ((a ^ a >> 3) & 1) << 31;
    b |= ((b ^ b >> 1 ^ b >> 2 ^ b >> 3) & 1) << 31;
    a >>= 1;
    b >>= 1;
  }
}

// One antenna port's channel over the 72 subcarriers, from its reference signals in a symbol of
// slot 1: every sixth subcarrier from first, joined up with straight lines.
static void portChannel(const Cf *symbol, int id, int l, int first, Cf out[WIDE]) {
  int8_t bits[24];
  gold((7 * 2 + l + 1) * (2 * id + 1) * 1024 + 2 * id + 1, 2 * 104, 24, bits);
  Cf at[12], smooth[12];
  for (int m = 0; m < 12; m++) at[m] = mulConj(symbol[6 * m + first], {bits[2 * m] * (float)M_SQRT1_2, bits[2 * m + 1] * (float)M_SQRT1_2});
  for (int m = 0; m < 12; m++) {
    const Cf &a = at[std::max(m - 1, 0)], &b = at[m], &c = at[std::min(m + 1, 11)];
    smooth[m] = {(a.re + 2 * b.re + c.re) / 4, (a.im + 2 * b.im + c.im) / 4};
  }
  for (int k = 0; k < WIDE; k++) {
    float where = std::clamp((k - first) / 6.0f, 0.0f, 11.0f);
    int m = std::min((int)where, 10);
    float t = where - m;
    out[k] = {smooth[m].re * (1 - t) + smooth[m + 1].re * t, smooth[m].im * (1 - t) + smooth[m + 1].im * t};
  }
}

// Undoes the rate 1/3 tail-biting convolutional code: soft[3 * i + s] is stream s of bit i.
static void viterbi(const float soft[120], uint8_t out[40]) {
  static const int LAPS = 3, STEPS = 40 * LAPS;           // round and round; the middle lap has settled
  static uint8_t from[STEPS][64];
  float score[64] = {}, next[64];
  for (int i = 0; i < STEPS; i++) {
    const float *s = soft + 3 * (i % 40);
    for (int to = 0; to < 64; to++) {                     // a state is the last 6 bits, newest on top
      float best = -1e30f;
      for (int old = 0; old < 2; old++) {
        int state = (to << 1 & 63) | old, reg = (to >> 5) << 6 | state;
        float v = score[state];
        v += __builtin_parity(reg & 0133) ? -s[0] : s[0];
        v += __builtin_parity(reg & 0171) ? -s[1] : s[1];
        v += __builtin_parity(reg & 0165) ? -s[2] : s[2];
        if (v > best) {
          best = v;
          from[i][to] = old;
        }
      }
      next[to] = best;
    }
    memcpy(score, next, sizeof score);
  }
  int state = std::max_element(score, score + 64) - score;
  for (int i = STEPS - 1; i >= 40; i--) {
    if (i < 80) out[i - 40] = state >> 5;
    state = (state << 1 & 63) | from[i][state];
  }
}

static bool readBroadcast(int pss, float errorHz, int id, LteInfo *info) {
  const float USEFUL = FS / SPACING, CP = 144 / 30.72e6f * FS, LONG_CP = 160 / 30.72e6f * FS;
  const float start = pss + USEFUL + LONG_CP, each = USEFUL + CP;
  if (start + 4 * each + SYMBOL > USED) return false;     // runs off the end of the snapshot
  static Cf y[5][WIDE], h[4][WIDE], other[WIDE];
  for (int l = 0; l < 5; l++) {
    subcarriers(start + l * each, errorHz, WIDE, y[l]);
    Cf turn = unit(-TWO_PI * errorHz / FS * l * each);    // the carrier offset kept turning in between
    for (Cf &v : y[l]) v = mul(v, turn);
  }

  // Ports 0 and 1 have references in symbols 0 and 4, ports 2 and 3 in symbol 1.
  const int v = id % 6;
  for (int p = 0; p < 2; p++) {
    portChannel(y[0], id, 0, (3 * p + v) % 6, h[p]);
    portChannel(y[4], id, 4, (3 - 3 * p + v) % 6, other);
    for (int k = 0; k < WIDE; k++) h[p][k] = {(h[p][k].re * 5 + other[k].re * 3) / 8, (h[p][k].im * 5 + other[k].im * 3) / 8};
    portChannel(y[1], id, 1, (3 - 3 * p + v) % 6, h[2 + p]);
  }

  static int8_t scramble[1920];
  static int scrambleId = -1;
  if (scrambleId != id) gold(id, 0, 1920, scramble);
  scrambleId = id;
  static const uint8_t COLUMNS[32] = {1, 17, 9, 25, 5, 21, 13, 29, 3, 19, 11, 27, 7, 23, 15, 31, 0, 16, 8, 24, 4, 20, 12, 28, 2, 18, 10, 26, 6, 22, 14, 30};

  Cf data[240];
  uint8_t place[240][2];
  int n = 0;
  for (int l = 0; l < 4; l++)
    for (int k = 0; k < WIDE; k++)
      if (l > 1 || k % 3 != id % 3) {                     // room is left for 4 ports' references
        place[n][0] = l;
        place[n++][1] = k;
      }
  for (int ports : {2, 1, 4}) {
    for (int i = 0; i < 240; i += 2) {
      int k0 = place[i][1], k1 = place[i + 1][1];
      Cf r0 = y[place[i][0]][k0], r1 = y[place[i + 1][0]][k1];
      if (ports == 1) {
        data[i] = mulConj(r0, h[0][k0]);
        data[i + 1] = mulConj(r1, h[0][k1]);
        continue;
      }
      int p = ports == 4 && i % 4 ? 1 : 0, q = ports == 4 ? p + 2 : 1;   // pairs of antennas take turns
      Cf a = mulConj(r0, h[p][k0]), b = mulConj(h[q][k1], r1), c = mulConj(r1, h[p][k1]), d = mulConj(h[q][k0], r0);
      data[i] = {a.re + b.re, a.im + b.im};
      data[i + 1] = {c.re - d.re, c.im - d.im};
    }
    for (int quarter = 0; quarter < 4; quarter++) {       // the message spans 4 frames: which is this?
      float sent[120] = {}, soft[120];
      const int8_t *s = scramble + 480 * quarter;
      for (int i = 0; i < 480; i++) sent[i % 120] += (i & 1 ? data[i / 2].im : data[i / 2].re) * s[i];
      int at = 0;
      for (int stream = 0; stream < 3; stream++)
        for (int c = 0; c < 32; c++)
          for (int r = 0; r < 2; r++) {
            int i = r * 32 + COLUMNS[c] - 24;
            if (i >= 0) soft[3 * i + stream] = sent[at++];
          }
      uint8_t bit[40];
      viterbi(soft, bit);
      unsigned crc = 0, check = 0, frame = 0, spare = 0;
      for (int i = 0; i < 24; i++) crc = (crc << 1 ^ ((crc >> 15 ^ bit[i]) & 1 ? 0x1021 : 0)) & 0xffff;
      for (int i = 24; i < 40; i++) check = check << 1 | bit[i];
      for (int i = 6; i < 14; i++) frame = frame << 1 | bit[i];
      for (int i = 14; i < 24; i++) spare = spare << 1 | bit[i];
      int width = bit[0] << 2 | bit[1] << 1 | bit[2];
      // The check is flipped by the number of ports, so it also proves that guess.
      if ((crc ^ check) != (ports == 1 ? 0u : ports == 2 ? 0xffffu : 0x5555u) || width > 5) continue;
      static const float MHZ[6] = {1.4f, 3, 5, 10, 15, 20};
      *info = {MHZ[width], ports, (int)(frame * 4 + quarter), (int)spare, bit[3] << 2 | bit[4] << 1 | bit[5]};
      return true;
    }
  }
  return false;
}

int lteFind(const uint32_t *samples, float offsetHz, float errorHz, float withinHz, LteCell found[3]) {
  return lteFindPolled(samples, offsetHz, errorHz, withinHz, found, nullptr, nullptr, false);
}

int lteFindPolled(const uint32_t *samples, float offsetHz, float errorHz, float withinHz, LteCell found[3],
                  bool (*stop)(void *), void *context, bool eager) {
  if (!lteBegin()) return 0;
  decimate(samples, offsetHz);

  // The energy of each symbol-long run. Samples are cut to 12 bits, so 133 squares fit.
  const int cut = std::max(0, bitsOf(x, 0, USED) - 11);
  auto square = [cut](Ci v) { v = {v.re >> cut, v.im >> cut}; return (uint32_t)(v.re * v.re + v.im * v.im); };
  uint32_t sum = 0;
  for (int t = 0; t < SYMBOL; t++) sum += square(x[t]);
  for (int t = 0; t < USED - SYMBOL; t++) {
    energy[t] = sum + 1;
    sum += square(x[t + SYMBOL]) - square(x[t]);
  }
  memcpy(spectrum, x, N * sizeof(Ci));
  forward(spectrum);
  const int lift = 19 - bitsOf(spectrum, 0, N);           // leaves room for the 10 bits a transform adds
  for (int i = 0; i < N; i++) spectrum[i] = {shifted(spectrum[i].re, lift), shifted(spectrum[i].im, lift)};

  const int first = (int)ceilf(SSS_BEFORE), last = USED - SYMBOL;
  const int step = 8, middle = lroundf(errorHz / BIN), reach = std::max(0, (int)ceilf(withinHz / BIN / step - 0.5f));
  int count = 0;
  bool halted = false;
  for (int u = 0; u < 3 && !halted; u++) {
    float best = 0;
    int at = 0, shift = 0;
    for (int h = -reach; h <= reach; h++) {
      if (stop && stop(context)) {
        halted = true;
        break;
      }
      int s = middle + h * step;
      memset(work, 0, N * sizeof(Ci));
      for (int k = -BAND; k <= BAND; k++) {
        int to = LTE_REVERSED[(k + s) & (N - 1)];
        work[to] = halfMulConj(spectrum[to], {LTE_REPLICA[u][k + BAND][0], LTE_REPLICA[u][k + BAND][1]});
      }
      inverse(work);
      const int drop = std::max(0, bitsOf(work, first, last) - 15);
      uint32_t topP = 0, topE = 1;                        // the best power over energy, compared without dividing
      int topAt = first;
      for (int t = first; t < last; t++) {
        int32_t re = work[t].re >> drop, im = work[t].im >> drop;
        uint32_t p = (uint32_t)(re * re) + (uint32_t)(im * im);
        if ((uint64_t)p * topE > (uint64_t)topP * energy[t]) topP = p, topE = energy[t], topAt = t;
      }
      // Undo the shifts, the replica's scale, and the halving in halfMulConj.
      float ratio = ldexpf((float)topP / topE, 2 * (drop - lift - cut) + 2) * LTE_REPLICA_PEAK * LTE_REPLICA_PEAK;
      if (ratio > best) best = ratio, at = topAt, shift = s;
    }
    if (halted) break;
    best /= (float)N * N * LTE_REPLICA_ENERGY;
    if (best < (eager ? PSS_EAGER : PSS_MIN)) continue;

    // The phase turned between the halves of the symbol refines the carrier offset.
    float coarse = shift * BIN;
    Ci half[2] = {};
    for (int t = 0; t < SYMBOL - 1; t++) {
      Ci r = {LTE_REPLICA_TIME[u][t][0], LTE_REPLICA_TIME[u][t][1]};
      Ci v = halfMulConj(x[at + t], r), w = turned(-shift * t);
      v = halfMul({v.re * 16, v.im * 16}, w);
      Ci &h = half[t >= (SYMBOL - 1) / 2];
      h.re += v.re;
      h.im += v.im;
    }
    Cf turn = mulConj({(float)half[1].re, (float)half[1].im}, {(float)half[0].re, (float)half[0].im});
    float error = coarse + atan2f(turn.im, turn.re) / TWO_PI * FS / ((SYMBOL - 1) / 2);

    Cf channel[62], received[62];
    subcarriers(at, error, 62, channel);
    for (int n = 0; n < 62; n++) channel[n] = mulConj(channel[n], pss[u][n]);
    float snr = cleanness(channel);
    subcarriers(at - SSS_BEFORE, error, 62, received);
    float score;
    bool second = false;
    int group = matchGroup(u, channel, received, &score, &second);
    if (score < (eager ? SSS_EAGER : SSS_MIN)) continue;
    float mean = ldexpf(best * energy[at], 2 * cut) / (ONE * ONE) / SYMBOL;
    found[count++] = {3 * group + u, 10 * log10f(mean + 1e-9f) - 20 * log10f(511), best, snr, error, at / (FS / 1e6f), second, {}};
    if (!eager && !second) readBroadcast(at, error, found[count - 1].id, &found[count - 1].info);
  }
  std::sort(found, found + count, [](const LteCell &a, const LteCell &b) { return a.dbfs > b.dbfs; });
  return count;
}
