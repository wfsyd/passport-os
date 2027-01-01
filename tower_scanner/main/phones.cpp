// SPDX-License-Identifier: GPL-3.0-or-later
// From tower-compare (GPL-3.0), firmware/src/phones.cpp, unchanged.
#include "phones.h"
#include <math.h>
#include <string.h>

// Uplinks sit 190 MHz below the towers in band 1 and 120 MHz below in band 7. Blocks are the tower
// blocks in esp32-tower-compare's places.h (ACMA register, 24 December 2026) moved down by that much.
struct Uplink { uint8_t carrier; short from, to; };
#define BAND7(first) {PHONE_TELSTRA, first, 2550}, {PHONE_OPTUS, 2550, 2570}
#define BAND1 {PHONE_TELSTRA, 1920, 1940}, {PHONE_OPTUS, 1940, 1960}, {PHONE_VODAFONE, 1960, 1980}
static const Uplink UPLINKS[PHONE_CITIES][7] = {
    {BAND1, BAND7(2510)},
    {{PHONE_VODAFONE, 1920, 1935}, {PHONE_TELSTRA, 1935, 1940}, {PHONE_OPTUS, 1940, 1960},
     {PHONE_TELSTRA, 1960, 1970}, {PHONE_VODAFONE, 1970, 1980}, BAND7(2500)},
    {BAND1, BAND7(2500)},
    {BAND1, BAND7(2510)},
    {{PHONE_TELSTRA, 1920, 1940}, {PHONE_OPTUS, 1940, 1960}, {PHONE_TELSTRA, 1960, 1970},
     {PHONE_VODAFONE, 1970, 1980}, BAND7(2510)},
    {BAND1, BAND7(2510)},
};

// Each hop covers 20 MHz, about what the receive filter passes.
static const short HOP_MHZ[PhoneActivity::HOPS] = {1930, 1950, 1970, 2510, 2530, 2550, 2560};
const int PhoneActivity::FIRST[2] = {1920, 2500};
const int PhoneActivity::LAST[2] = {1980, 2570};

static const float BURST_DB = 6;       // this far above the background counts as a burst
// To count as another phone a block must stand out by PHONE_DB, with a gap at the background beside it.
static const float PHONE_DB = 9, GAP_DB = 3;
static const float FAINT_DB = 20;      // this far below the strongest could be its splatter
static const float MIRROR_DB = 12;     // this far below a block opposite it could be its reflection
static const float SPUR_MHZ = 0.25f;   // ignored each side of the board's own lines
static const float NEWEST = 0.4f;      // how much the latest pass counts towards the busy bar

const char *phoneCarrierName(int c) {
  static const char *const N[] = {"Telstra", "Optus", "Vodafone"};
  return c >= 0 && c < PHONE_CARRIERS ? N[c] : "?";
}
const char *phoneCityName(int c) {
  static const char *const N[] = {"Hobart", "Syd/Melb", "Brisbane", "Perth/Adel", "Canberra", "Darwin"};
  return c >= 0 && c < PHONE_CITIES ? N[c] : "?";
}
int phoneCarrierAt(int city, float mhz) {
  if (city < 0 || city >= PHONE_CITIES) return -1;
  for (const Uplink &u : UPLINKS[city])
    if (u.to && mhz >= u.from && mhz < u.to) return u.carrier;
  return -1;
}

// The crystal and the 48 MHz clock leave a line on every multiple. So does the tuned frequency.
static bool spur(float mhz, float centre) {
  return fabsf(mhz - centre) < SPUR_MHZ || fabsf(mhz - 40 * roundf(mhz / 40)) < SPUR_MHZ ||
         fabsf(mhz - 48 * roundf(mhz / 48)) < SPUR_MHZ;
}

void PhoneActivity::begin(int city) {
  city_ = city >= 0 && city < PHONE_CITIES ? city : 0;
  hop_ = dwell_ = passes_ = 0;
  clippedMs_ = 0;
  memset(floor_, 0, sizeof floor_);
  memset(learned_, 0, sizeof learned_);
  memset(tally_, 0, sizeof tally_);
  memset(history_, 0, sizeof history_);
  memset(together_, 0, sizeof together_);
}

int PhoneActivity::tuneMhz() const { return HOP_MHZ[hop_]; }

// The radio leaves a weak copy of every signal the same distance the other side of the tuned
// frequency. True if MHz i of the hop is that copy of something much stronger.
static bool mirrored(const float *level, const bool *have, int i) {
  const int m = 19 - i;
  for (int j = m - 1; j <= m + 1; j++)
    if (j >= 0 && j < 20 && have[j] && level[i] < level[j] - MIRROR_DB) return true;
  return false;
}

// Blocks in one snapshot that need separate phones. In 4G each phone gets its own slice at any instant.
static int countBlocks(const float *above, const float *level, const int8_t *owner, int carrier, int city, int tuned) {
  float strongest = -1e9f;
  for (int i = 0; i < 20; i++)
    if (owner[i] >= 0 && level[i] > strongest) strongest = level[i];
  int count = 0, first[20], last[20];
  bool gap = true;
  float beside = 1e9f;  // level of the last busy MHz
  for (int i = 0; i < 20; i++) {
    if (owner[i] != carrier) { gap = true; continue; }
    if (above[i] < GAP_DB) {
      // A constant noise line hides a burst on top of it, but then the level hasn't dropped.
      if (level[i] < beside - BURST_DB) gap = true;
      continue;
    }
    beside = level[i];
    if (!gap && count) last[count - 1] = i;
    if (!gap || above[i] < PHONE_DB || level[i] < strongest - FAINT_DB) continue;
    const int m = 19 - i;  // the same distance the other side of the tuned frequency
    bool reflection = false;
    for (int j = m - 1; j <= m + 1; j++)
      if (j >= 0 && j < 20 && owner[j] >= 0 && level[i] < level[j] - MIRROR_DB) reflection = true;
    if (reflection) continue;
    first[count] = last[count] = i;
    count++;
    gap = false;
  }
  // A phone's control messages sit at both outer edges of its carrier at once: narrow blocks at both
  // edges of the carrier's frequencies are one phone, not two.
  if (count >= 2) {
    const int low = first[0], high = last[count - 1];
    const bool lowEdge = last[0] - low <= 1 && phoneCarrierAt(city, tuned - 10 + low - 0.5f) != carrier;
    const bool highEdge = high - first[count - 1] <= 1 && phoneCarrierAt(city, tuned - 10 + high + 1.5f) != carrier;
    if (lowEdge && highEdge) count--;
  }
  return count;
}

bool PhoneActivity::add(const float *db, int bins, float centre, float span, uint32_t now, bool clipped) {
  const int tuned = HOP_MHZ[hop_];
  if (bins < 32 || span < 20 || fabsf(centre - tuned) > 0.5f) return true;  // not what was asked for
  if (clipped) clippedMs_ = now ? now : 1;

  int from = tuned - 10, to = tuned + 10;
  if (hop_ == HOPS - 1) from = 2560;  // the rest of this hop belongs to the one before
  const int band = tuned < 2200 ? 0 : 1;
  const float step = span / bins, low = centre - span / 2;
  int wide[PHONE_CARRIERS] = {}, best[PHONE_CARRIERS] = {}, ready[PHONE_CARRIERS] = {};
  float top[PHONE_CARRIERS] = {};
  float aboveAt[20] = {}, levelAt[20] = {}, measured[20] = {};
  bool have[20] = {};
  int8_t owner[20];
  memset(owner, -1, sizeof owner);

  for (int i = 0; i < 20; i++) {  // every MHz of the hop, whoever owns it
    const int mhz = tuned - 10 + i;
    float sum = 0;
    int used = 0;
    int bin = (int)ceilf((mhz - low) / step - 0.5f);
    for (bin = bin < 0 ? 0 : bin; bin < bins; bin++) {
      const float f = low + (bin + 0.5f) * step;
      if (f >= mhz + 1) break;
      if (spur(f, centre)) continue;
      sum += powf(10, db[bin] / 10);
      used++;
    }
    if (used && sum > 0) measured[i] = 10 * log10f(sum / used), have[i] = true;
  }

  // The strongest burst in this snapshot, and whose it is.
  float strongest = -1e9f;
  int strongestCarrier = -1;
  for (int mhz = from; mhz < to; mhz++) {
    const int carrier = phoneCarrierAt(city_, mhz + 0.5f), i = mhz - tuned + 10;
    const int slot = band ? 60 + mhz - FIRST[1] : mhz - FIRST[0];
    if (carrier < 0 || !have[i] || learned_[slot] < LEARN) continue;
    if (measured[i] - floor_[slot] >= BURST_DB && !mirrored(measured, have, i) && measured[i] > strongest)
      strongest = measured[i], strongestCarrier = carrier;
  }

  for (int mhz = from; mhz < to; mhz++) {
    const int carrier = phoneCarrierAt(city_, mhz + 0.5f);
    const int i = mhz - tuned + 10;
    if (carrier < 0 || !have[i]) continue;
    const float level = measured[i];
    const int slot = band ? 60 + mhz - FIRST[1] : mhz - FIRST[0];
    float &floor = floor_[slot];
    uint8_t &learned = learned_[slot];
    if (learned < LEARN) {
      // Fall quickly at first, in case it started during a burst, then settle in small steps.
      const float jump = level - floor;
      floor = !learned ? level
              : learned < LEARN / 2 ? floor + (jump < 0 ? jump * 0.5f : 0.15f)
              : floor + 0.4f * (jump > 1 ? 1 : jump < -3 ? -3 : jump);
      learned++;
      continue;
    }
    ready[carrier]++;
    float above = level - floor;
    // A mirror of something much stronger opposite, or spill from a much stronger burst on another
    // carrier: neither a burst here nor the background.
    const bool mirror = above >= BURST_DB && (mirrored(measured, have, i) ||
                                              (carrier != strongestCarrier && level < strongest - FAINT_DB));
    if (mirror) above = 0;
    aboveAt[i] = above;
    levelAt[i] = level;
    owner[i] = (int8_t)carrier;
    if (mirror) continue;
    if (above >= BURST_DB) {
      wide[carrier]++;
      if (above > top[carrier]) { top[carrier] = above; best[carrier] = mhz; }
      floor += 0.004f;  // a new constant noise is absorbed in the end, a long upload isn't
    } else {
      floor += above > 0 ? 0.03f : -0.05f;
    }
  }

  for (int c = 0; c < PHONE_CARRIERS; c++) {
    if (!ready[c]) continue;
    Tally &t = tally_[c];
    t.looks++;
    if (!wide[c]) continue;
    t.hits++;
    int n = clipped ? 1 : countBlocks(aboveAt, levelAt, owner, c, city_, tuned);  // clipping makes extra blocks
    if (n < 1) n = 1;
    if (n > MOST) n = MOST;
    for (; n; n--)
      if (together_[c][0][n] < 255) together_[c][0][n]++;
    t.strength = top[c]; t.mhz = best[c]; t.width = wide[c]; t.heardMs = now;
  }

  if (++dwell_ < DWELL) return false;
  dwell_ = 0;
  // A carrier scores its busiest hop, so a quiet second band doesn't water it down.
  for (Tally &t : tally_) {
    const float share = t.looks ? (float)t.hits / t.looks : 0;
    if (share > t.pass) t.pass = share;
    t.heard |= t.looks > 0;
    t.hits = t.looks = 0;
  }
  if (++hop_ == HOPS) {
    hop_ = 0;
    passes_++;
    for (int c = 0; c < PHONE_CARRIERS; c++) {
      Tally &t = tally_[c];
      t.busy += (t.pass - t.busy) * NEWEST;
      memmove(history_[c] + 1, history_[c], HISTORY - 1);
      history_[c][0] = (uint8_t)(255 * t.pass);
      t.pass = 0;
      memmove(together_[c][1], together_[c][0], sizeof together_[c][0] * (RECENT - 1));
      memset(together_[c][0], 0, sizeof together_[c][0]);
    }
  }
  return true;
}

PhoneStatus PhoneActivity::status(int c) const {
  PhoneStatus s = {};
  if (c < 0 || c >= PHONE_CARRIERS) return s;
  const Tally &t = tally_[c];
  s.busy = t.busy; s.strength = t.strength; s.mhz = t.mhz; s.width = t.width; s.heardMs = t.heardMs;
  s.level = !t.heard ? PHONE_LEARNING : t.busy < 0.02f ? PHONE_QUIET : t.busy < 0.25f ? PHONE_SOME : PHONE_BUSY;
  // One sighting is enough for one phone. More than one has to be seen twice, in case of a fluke.
  for (int n = 1; n <= MOST; n++) {
    int seen = 0;
    for (int i = 0; i < RECENT; i++) seen += together_[c][i][n];
    if (seen >= (n == 1 ? 1 : 2)) s.atLeast = n;
  }
  return s;
}

uint8_t PhoneActivity::history(int c, int age) const {
  return c >= 0 && c < PHONE_CARRIERS && age >= 0 && age < HISTORY ? history_[c][age] : 0;
}
