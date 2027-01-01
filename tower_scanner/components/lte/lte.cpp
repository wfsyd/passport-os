// Derived from tower-compare (GPL-3.0), firmware/src/lte.cpp. Same algorithm and results; the
// changes are for the scanner's memory map (see the README):
//  - x, spectrum, work and the energy table (56 KB) live in the scratch bank 0x3fca0000, which the
//    capture engine owns between snapshots. Their contents are lost at every capture.
//  - twiddles, the bit-reversal table and the PSS replica spectrum (bins -BAND..BAND) are const
//    tables in flash (lte_tables.h, from scripts/gen_lte_tables.py), not RAM.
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
static const float PSS_MIN = 0.16f, SSS_MIN = 0.18f;      // set in test/lte_test.cpp
static constexpr float TWO_PI = 2 * (float)M_PI;
static_assert(BAND == LTE_TABLE_BAND, "regenerate lte_tables.h");

struct Cf { float re, im; };
static inline Cf mul(Cf a, Cf b) { return {a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re}; }
static inline Cf mulConj(Cf a, Cf b) { return {a.re * b.re + a.im * b.im, a.im * b.re - a.re * b.im}; }
static inline float power(Cf a) { return a.re * a.re + a.im * a.im; }
static inline Cf unit(float angle) { return {cosf(angle), sinf(angle)}; }
static inline Cf twiddle(int i) { return {LTE_TWIDDLE[i][0], LTE_TWIDDLE[i][1]}; }

#ifdef ESP_PLATFORM
// The capture bank's lower half. Nothing else may live here (receiver.c reserves it).
#define LTE_SCRATCH_ADDR ((uint8_t *)0x3fca0000)
#endif

static Cf *x, *spectrum, *work;                           // scratch
static float *energy;                                     // scratch, N + 1 entries
static float taps[TAPS];
static Cf pss[3][62];                                     // by subcarrier
static int8_t sssM[31], sssC[31], sssZ[31];               // the ±1 sequences behind the SSS

static int carrier(int n) { return n < 31 ? n - 31 : n - 30; }   // skips the centre

// Natural order in, bit-reversed out; and back. Neither scales.
static void forward(Cf *d) {
  for (int half = N / 2, step = 1; half; half /= 2, step *= 2)
    for (int g = 0; g < N; g += 2 * half)
      for (int i = 0; i < half; i++) {
        Cf a = d[g + i], b = d[g + i + half];
        d[g + i] = {a.re + b.re, a.im + b.im};
        d[g + i + half] = mulConj({a.re - b.re, a.im - b.im}, twiddle(i * step));
      }
}
static void inverse(Cf *d) {
  for (int half = 1, step = N / 2; half < N; half *= 2, step /= 2)
    for (int g = 0; g < N; g += 2 * half)
      for (int i = 0; i < half; i++) {
        Cf a = d[g + i], b = mul(d[g + i + half], twiddle(i * step));
        d[g + i] = {a.re + b.re, a.im + b.im};
        d[g + i + half] = {a.re - b.re, a.im - b.im};
      }
}

static void sequence(int8_t out[31], int tapMask) {       // x(i+5) = sum of the tapped x(i+k) mod 2
  int s[31] = {0, 0, 0, 0, 1};
  for (int i = 0; i + 5 < 31; i++) {
    s[i + 5] = 0;
    for (int k = 0; k < 5; k++) if (tapMask >> k & 1) s[i + 5] ^= s[i + k];
  }
  for (int i = 0; i < 31; i++) out[i] = 1 - 2 * s[i];
}

bool lteBegin() {
  if (x) return true;
#ifdef ESP_PLATFORM
  uint8_t *scratch = LTE_SCRATCH_ADDR;
#else
  const size_t bytes = 3 * N * sizeof(Cf) + (N + 1) * sizeof(float);
  uint8_t *scratch = (uint8_t *)malloc(bytes);
  if (!scratch) return false;
#endif
  x = (Cf *)scratch;
  spectrum = x + N;
  work = spectrum + N;
  energy = (float *)(work + N);

  float sum = 0;
  for (int i = 0; i < TAPS; i++) {                        // low pass at 0.95 MHz
    float t = i - (TAPS - 1) / 2.0f, c = 2 * 0.95f / 16;
    taps[i] = sinf((float)M_PI * c * t) / ((float)M_PI * t) * (0.54f - 0.46f * cosf(TWO_PI * i / (TAPS - 1)));
    sum += taps[i];
  }
  for (float &t : taps) t /= sum;

  static const int roots[3] = {25, 29, 34};
  for (int u = 0; u < 3; u++)
    for (int n = 0; n < 62; n++) {
      int m = n < 31 ? n * (n + 1) : (n + 1) * (n + 2);
      pss[u][n] = unit(-(float)M_PI * ((roots[u] * m) % 126) / 63);
    }
  sequence(sssM, 0b00101);
  sequence(sssC, 0b01001);
  sequence(sssZ, 0b10111);
  return true;
}

// Mixes offsetHz down to zero, filters and decimates into x[].
static void decimate(const uint32_t *in, float offsetHz) {
  static Cf ring[TAPS * 2];                               // written twice, so a run never wraps
  Cf turn = unit(-TWO_PI * offsetHz / 16e6f), phase = {1, 0};
  int out = 0, meanI = 0, meanQ = 0;                      // the receiver's own spike, at the tuned frequency
  for (int i = 0; i < LTE_SAMPLES; i++) {
    meanI += (int32_t)(in[i] << 12) >> 22;
    meanQ += (int32_t)(in[i] << 22) >> 22;
  }
  const Cf mean = {(float)meanI / LTE_SAMPLES, (float)meanQ / LTE_SAMPLES};
  for (int i = 0; i < LTE_SAMPLES && out < USED; i++) {
    Cf s = mul({((int32_t)(in[i] << 12) >> 22) - mean.re, ((int32_t)(in[i] << 22) >> 22) - mean.im}, phase);
    phase = mul(phase, turn);
    if ((i & 255) == 255) {                               // stops rounding from growing
      float k = 1.5f - 0.5f * power(phase);
      phase = {phase.re * k, phase.im * k};
    }
    int at = i % TAPS;
    ring[at] = ring[at + TAPS] = s;
    if (i < TAPS - 1 || (i - TAPS + 1) % DECIMATE) continue;
    const Cf *r = ring + at + 1;
    float re = 0, im = 0;
    for (int k = 0; k < TAPS; k++) {
      re += r[k].re * taps[k];
      im += r[k].im * taps[k];
    }
    x[out++] = {re, im};
  }
  while (out < N) x[out++] = {0, 0};
}

// The middle count subcarriers of the symbol starting at start, which may fall between samples.
static void subcarriers(float start, float errorHz, int count, Cf *out) {
  int first = (int)floorf(start);
  float late = start - first;
  for (int n = 0; n < count; n++) {
    int k = n - count / 2;
    float w = TWO_PI * ((k < 0 ? k : k + 1) * SPACING + errorHz) / FS;
    Cf turn = unit(-w), phase = unit(w * late), sum = {0, 0};
    for (int t = 0; t < SYMBOL; t++) {
      Cf v = mul(x[first + t], phase);
      sum.re += v.re;
      sum.im += v.im;
      phase = mul(phase, turn);
    }
    out[n] = sum;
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
  Cf y[62];
  float energyY = 0, energyH = 0;
  for (int n = 0; n < 62; n++) {
    y[n] = mulConj(received[n], channel[n]);
    energyY += power(received[n]);
    energyH += power(channel[n]);
  }
  float best = 0;
  int group = 0;
  for (int id = 0; id < 168; id++) {
    int q1 = id / 30, q = (id + q1 * (q1 + 1) / 2) / 30, mm = id + q * (q + 1) / 2;
    int m0 = mm % 31, m1 = (m0 + mm / 31 + 1) % 31;
    for (int half = 0; half < 2; half++) {                // the two in a 10 ms frame differ
      int a = half ? m1 : m0, b = half ? m0 : m1;
      Cf sum = {0, 0};
      for (int n = 0; n < 31; n++) {
        int even = sssM[(n + a) % 31] * sssC[(n + u) % 31];
        int odd = sssM[(n + b) % 31] * sssC[(n + u + 3) % 31] * sssZ[(n + a % 8) % 31];
        sum.re += even * y[2 * n].re + odd * y[2 * n + 1].re;
        sum.im += even * y[2 * n].im + odd * y[2 * n + 1].im;
      }
      float s = power(sum) / (energyY * energyH + 1e-9f);
      if (s > best) {
        best = s;
        group = id;
        *second = half;
      }
    }
  }
  *score = best;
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
  return lteFindPolled(samples, offsetHz, errorHz, withinHz, found, nullptr, nullptr);
}

int lteFindPolled(const uint32_t *samples, float offsetHz, float errorHz, float withinHz, LteCell found[3],
                  bool (*stop)(void *), void *context) {
  if (!lteBegin()) return 0;
  decimate(samples, offsetHz);
  energy[0] = 0;
  for (int i = 0; i < N; i++) energy[i + 1] = energy[i] + power(x[i]);
  memcpy(spectrum, x, N * sizeof(Cf));
  forward(spectrum);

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
      memset(work, 0, N * sizeof(Cf));
      for (int k = -BAND; k <= BAND; k++) {
        int to = LTE_REVERSED[(k + s) & (N - 1)];
        Cf r = {LTE_REPLICA[u][k + BAND][0], LTE_REPLICA[u][k + BAND][1]};
        work[to] = mulConj(spectrum[to], r);
      }
      inverse(work);
      for (int t = first; t < last; t++) {
        float p = power(work[t]), e = energy[t + SYMBOL] - energy[t];
        if (p > best * e) {
          best = p / (e + 1e-9f);
          at = t;
          shift = s;
        }
      }
    }
    if (halted) break;
    best /= (float)N * N * LTE_REPLICA_ENERGY;
    if (best < PSS_MIN) continue;

    // The phase turned between the halves of the symbol refines the carrier offset.
    float coarse = shift * BIN;
    Cf half[2] = {};
    for (int t = 0; t < SYMBOL - 1; t++) {
      Cf r = {0, 0};
      // Undo the replica's spectrum the slow way once: only for a likely cell.
      for (int n = 0; n < 62; n++) {
        Cf v = mul(pss[u][n], unit(TWO_PI * carrier(n) * SPACING / FS * t));
        r.re += v.re;
        r.im += v.im;
      }
      Cf v = mul(mulConj(x[at + t], r), unit(-TWO_PI * coarse / FS * t));
      Cf &h = half[t >= (SYMBOL - 1) / 2];
      h.re += v.re;
      h.im += v.im;
    }
    Cf turned = mulConj(half[1], half[0]);
    float error = coarse + atan2f(turned.im, turned.re) / TWO_PI * FS / ((SYMBOL - 1) / 2);

    Cf channel[62], received[62];
    subcarriers(at, error, 62, channel);
    for (int n = 0; n < 62; n++) channel[n] = mulConj(channel[n], pss[u][n]);
    float snr = cleanness(channel);
    subcarriers(at - SSS_BEFORE, error, 62, received);
    float score;
    bool second = false;
    int group = matchGroup(u, channel, received, &score, &second);
    if (score < SSS_MIN) continue;
    float mean = best * (energy[at + SYMBOL] - energy[at]) / SYMBOL;
    found[count++] = {3 * group + u, 10 * log10f(mean + 1e-9f) - 20 * log10f(511), best, snr, error, at / (FS / 1e6f), second, {}};
    if (!second) readBroadcast(at, error, found[count - 1].id, &found[count - 1].info);
  }
  std::sort(found, found + count, [](const LteCell &a, const LteCell &b) { return a.dbfs > b.dbfs; });
  return count;
}
