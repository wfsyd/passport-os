// Watching for Starlink's phone service: how strong its two carriers are, and a log of the passes.
// No hardware here.
//
// Its satellites send ordinary 4G on two 5 MHz carriers, centred on 2622.5 and 2627.5 MHz. They
// fill 2620-2630 MHz, which Telstra holds.
//
// From tower-compare (GPL-3.0), firmware/src/starlink.h, with a shorter list.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
#include "spectrum.h"

static const int STARLINK_MHZ = 2625, STARLINK_CARRIERS = 2;
static const int STARLINK_KHZ[STARLINK_CARRIERS] = {2622500, 2627500};
static const float STARLINK_WITHIN_HZ = 60000;    // the most a satellite's speed can shift it here

// A carrier's strength in dB above noise. Power is the mean of each bin at 40 MS/s, tuned to
// STARLINK_MHZ; noise is one bin's, in dBFS. The median ignores what spills in from Telstra's
// carrier next door, and only the middle 4 MHz counts.
inline float starlinkStrength(const float power[SPECTRUM_BINS], float noise, int khz) {
  std::vector<float> v;
  const int middle = SPECTRUM_BINS / 2, at = middle + lroundf((khz / 1000.0f - STARLINK_MHZ) * SPECTRUM_BINS / 40);
  const int half = 2 * SPECTRUM_BINS / 40;
  for (int b = at - half; b <= at + half; b++) v.push_back(power[b]);
  std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
  return spectrum_dbfs(v[v.size() / 2]) - noise;
}

struct StarlinkPass {
  int khz;
  int64_t first, last;                       // seconds
  float peak;                                // dB above noise
  int id;                                    // the cell's, or -1 if only a signal was seen
  float shiftHz;                             // from its proper frequency, when last heard
};

// One entry a pass for each cell on each carrier, newest first. A gap of GAP seconds ends a pass.
class StarlinkLog {
 public:
  static const int GAP = 15, MOST = 12, STEADY = 3;
  std::vector<StarlinkPass> passes;

  // Call for every look at a carrier. Only STEADY clear ones in a row count: a phone or Wi-Fi close
  // by makes bursts that last one.
  void look(int carrier, float strength, bool clear, int64_t now) {
    if (!clear) row[carrier] = 0;
    else {
      if (!row[carrier]++) began[carrier] = now, peak[carrier] = strength;
      peak[carrier] = std::max(peak[carrier], strength);
      if (row[carrier] >= STEADY) signal(STARLINK_KHZ[carrier], peak[carrier], began[carrier], now);
    }
  }

  void cell(int khz, int id, float strength, float shiftHz, int64_t now) {
    StarlinkPass *mine = nullptr;
    for (StarlinkPass &p : passes)
      if (p.khz == khz && now - p.last <= GAP && (p.id == id || (p.id < 0 && !mine))) {
        mine = &p;
        if (p.id == id) break;
      }
    if (!mine) {
      add({khz, now, now, strength, id, shiftHz});
      return;
    }
    mine->id = id;
    mine->last = now;
    mine->peak = std::max(mine->peak, strength);
    mine->shiftHz = shiftHz;
  }

 private:
  int row[STARLINK_CARRIERS] = {};           // clear looks so far
  int64_t began[STARLINK_CARRIERS] = {};
  float peak[STARLINK_CARRIERS] = {};

  void signal(int khz, float strength, int64_t from, int64_t now) {
    for (StarlinkPass &p : passes) {
      if (p.khz != khz || now - p.last > GAP) continue;
      p.first = std::min(p.first, from);
      p.last = now;
      p.peak = std::max(p.peak, strength);
      return;                                // the newest: older cells may be gone
    }
    add({khz, from, now, strength, -1, 0});
  }
  void add(const StarlinkPass &p) {
    passes.insert(passes.begin(), p);
    if (passes.size() <= MOST) return;
    for (size_t i = passes.size(); i-- > 1;)  // the oldest that was never decoded, if there is one
      if (passes[i].id < 0) {
        passes.erase(passes.begin() + i);
        return;
      }
    passes.pop_back();
  }
};
