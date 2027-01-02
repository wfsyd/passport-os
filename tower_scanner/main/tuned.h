// Did the radio really tune to where it was told? GPL-3.0. No hardware here.
//
// The board's 40 MHz crystal leaves a faint steady line on every multiple of 40 MHz. Tuned to 40 n + 4,
// the receiver must show one 4 MHz below its middle, and tuned to 40 n + 6, 6 MHz below. A line that
// moves like that means the radio followed. Nothing there means little by itself: the line may just be
// too faint, so scan_modes.cpp compares it with frequencies where the radio is known to work.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include "spectrum.h"

static const float TUNED_LINE_DB = 6;       // above its surroundings, in the mean of 120 or so transforms

// How far a narrow line at offsetMhz from the tuned frequency stands above what is around it, in dB.
// mean is the average power of each bin at span MS/s.
inline float tunedLine(const float mean[SPECTRUM_BINS], float offsetMhz, int span = 16) {
  const int at = (int)SPECTRUM_BINS / 2 + (int)lroundf(offsetMhz * SPECTRUM_BINS / span);
  float beside[24], top = 0;
  int n = 0;
  for (int b = at - 15; b <= at + 15; b++) {
    if (b < 0 || b >= (int)SPECTRUM_BINS) continue;
    if (abs(b - at) <= 2) top = std::max(top, mean[b]);
    else if (abs(b - at) >= 4) beside[n++] = mean[b];
  }
  if (n < 12) return 0;
  std::nth_element(beside, beside + n / 2, beside + n);
  return spectrum_dbfs(top) - spectrum_dbfs(beside[n / 2]);
}

// The multiple of 40 MHz to use between from and to MHz (or the nearest to them), and which side of it to
// tune to, so that both places are in the block if they can be. Returns the sign of the step.
inline int tunedLineFor(int from, int to, int *line) {
  const int middle = (from + to) / 2;
  *line = (middle + 20) / 40 * 40;
  const int above = std::abs(*line + 5 - middle), below = std::abs(*line - 5 - middle);
  return above <= below ? 1 : -1;
}

// Two means, tuned to line + 4 * side and line + 6 * side: does the line move as it should? One that stays
// in the same place on the screen is the receiver's own.
inline bool tunedMoved(const float near[SPECTRUM_BINS], const float far[SPECTRUM_BINS], int side) {
  return tunedLine(near, -4.0f * side) >= TUNED_LINE_DB && tunedLine(far, -6.0f * side) >= TUNED_LINE_DB &&
         tunedLine(near, -6.0f * side) < TUNED_LINE_DB && tunedLine(far, -4.0f * side) < TUNED_LINE_DB;
}
