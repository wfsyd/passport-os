// SPDX-License-Identifier: GPL-3.0-or-later
// Phone activity: hops across the bands phones transmit on and works out how busy each carrier is.
// Receive only. It sees that something is transmitting, never who or what.
// The count is the fewest phones that explain what it saw, not a total.
//
// From tower-compare (GPL-3.0), firmware/src/phones.h, with a shorter history.
#pragma once
#include <stdint.h>

enum PhoneCarrier { PHONE_TELSTRA, PHONE_OPTUS, PHONE_VODAFONE, PHONE_CARRIERS };
enum PhoneCity {
  PHONE_HOBART, PHONE_SYDNEY_MELBOURNE, PHONE_BRISBANE, PHONE_PERTH_ADELAIDE, PHONE_CANBERRA,
  PHONE_DARWIN, PHONE_CITIES
};
enum PhoneLevel { PHONE_LEARNING, PHONE_QUIET, PHONE_SOME, PHONE_BUSY };

const char *phoneCarrierName(int carrier);
const char *phoneCityName(int city);
// Who has this uplink MHz in this city, or -1.
int phoneCarrierAt(int city, float mhz);

struct PhoneStatus {
  PhoneLevel level;
  float busy;        // 0 to 1: share of recent snapshots with a burst, on the carrier's busiest hop
  float strength;    // dB above the background, latest burst
  int mhz;           // where that burst was, 0 if none yet
  int width;         // roughly how wide it was, MHz
  uint32_t heardMs;  // when, valid if mhz is not 0
  int atLeast;       // phones sending at the same instant lately: 0, 1, 2... up to MOST
};

class PhoneActivity {
 public:
  static const int FIRST[2], LAST[2];
  static const int HOPS = 7, SLOTS = 130, HISTORY = 112, MOST = 4;

  void begin(int city);            // also forgets the learned background
  int city() const { return city_; }
  int tuneMhz() const;             // what the receiver should be tuned to now
  // One snapshot's spectrum. db: power per bin in dB, lowest frequency first, not smoothed or held.
  // clipped: the capture hit full scale. Returns true when it is time to retune to tuneMhz().
  bool add(const float *db, int bins, float centreMhz, float spanMhz, uint32_t nowMs, bool clipped);
  PhoneStatus status(int carrier) const;
  // 0 to 255 for each full pass over the bands, age 0 is the newest.
  uint8_t history(int carrier, int age) const;
  int passes() const { return passes_; }
  // Something very close is overloading the receiver, so it may show up on the wrong carriers.
  bool overloaded(uint32_t nowMs) const { return clippedMs_ && nowMs - clippedMs_ < 5000; }

 private:
  static const int DWELL = 6, LEARN = 18, RECENT = 10;
  struct Tally { float busy, pass, strength; int mhz, width, hits, looks; uint32_t heardMs; bool heard; };
  int city_, hop_, dwell_, passes_;
  uint32_t clippedMs_;
  float floor_[SLOTS];
  uint8_t learned_[SLOTS];
  Tally tally_[PHONE_CARRIERS];
  uint8_t history_[PHONE_CARRIERS][HISTORY];
  uint8_t together_[PHONE_CARRIERS][RECENT][MOST + 1];  // snapshots with at least n, by pass
};
