// Arithmetic shared by the 4G finder (lte.cpp), the network reader (network.cpp) and the 5G finder
// (nr.cpp). Not for the rest of the program. GPL-3.0.
#pragma once
#include <math.h>
#include <stdint.h>

// The capture bank's lower half, free between captures. Each finder uses it from the start.
static const int LTE_SCRATCH_SIZE = 64 * 1024;
uint8_t *lteScratch();

struct Cf { float re, im; };
static inline Cf mul(Cf a, Cf b) { return {a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re}; }
static inline Cf mulConj(Cf a, Cf b) { return {a.re * b.re + a.im * b.im, a.im * b.re - a.re * b.im}; }
static inline float power(Cf a) { return a.re * a.re + a.im * a.im; }
static inline Cf unit(float angle) { return {cosf(angle), sinf(angle)}; }

struct Ci { int32_t re, im; };
static inline int32_t mulh(int32_t a, int32_t b) { return (int32_t)((int64_t)a * b >> 32); }   // a * b(Q31) / 2
static inline Ci halfMul(Ci a, Ci b) { return {mulh(a.re, b.re) - mulh(a.im, b.im), mulh(a.re, b.im) + mulh(a.im, b.re)}; }
static inline Ci halfMulConj(Ci a, Ci b) { return {mulh(a.re, b.re) + mulh(a.im, b.im), mulh(a.im, b.re) - mulh(a.re, b.im)}; }
extern const Ci *lteTwiddles;                             // half a turn in 1024 steps
static inline Ci turned(uint32_t step) {                  // exp(j 2 pi step / 2048)
  Ci t = lteTwiddles[step & 1023];
  return step & 1024 ? Ci{-t.re, -t.im} : t;
}
static inline Ci oscillator(uint32_t phase) { return turned((phase + (1u << 20)) >> 21); }     // phase: 2^32 is a turn
static inline uint32_t cycles(float turnsPerStep) { return (uint32_t)(int64_t)(turnsPerStep * 4294967296.0f); }

// In place over 2048 points. Natural order in, bit-reversed out; and back. Neither scales.
void lteForward(Ci *d);
void lteInverse(Ci *d);
extern const uint16_t *const lteReversed;                 // the order lteForward leaves things in
// How many bits the largest part of d[from..to] needs, without its sign.
int bitsOf(const Ci *d, int from, int to);
static inline int32_t shifted(int32_t v, int left) { return left >= 0 ? v << left : v >> -left; }

// Undoes the rate 1/3 tail-biting convolutional code (36.212 5.1.3.1) over n bits: soft[3 * i + s] is
// stream s of bit i, positive for 0. Uses 24 * n bytes of stack.
static const int LTE_VITERBI_MOST = 72;
void lteViterbi(const int16_t *soft, int n, uint8_t *out);
