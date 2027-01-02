// SPDX-License-Identifier: GPL-3.0-or-later
// c++ -std=c++17 -Wall -I<folder with phones.h> phones_test.cpp phones.cpp -o /tmp/phones_test && /tmp/phones_test
#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <algorithm>
#include <functional>
#include <random>
#include "phones.h"

static std::mt19937 rng(1);
static const int N = 512;
static uint32_t now;
// Extra power in linear units above noise of 1, for a frequency and a snapshot number.
typedef std::function<float(float, int)> Signal;

static void run(PhoneActivity &p, int snapshots, Signal signal, bool clipped = false) {
  std::exponential_distribution<float> noise(1);  // a single raw FFT, the worst case
  static float db[N];
  for (int k = 0; k < snapshots; k++) {
    const float centre = p.tuneMhz();
    for (int i = 0; i < N; i++) {
      const float off = (i + 0.5f) * 40 / N - 20, f = centre + off;
      float power = (1 + signal(f, k)) * noise(rng);
      for (int m : {40, 48})  // the board's own lines, which are steady
        if (fabsf(f - m * roundf(f / m)) < 0.1f) power += 300;
      if (fabsf(off) < 0.1f) power += 1000;                    // centre spike
      if (fabsf(f - 1953.3f) < 0.1f) power += 50;              // another constant line
      power *= 1 / (1 + powf(off / 11, 12));                   // receive filter
      db[i] = -70 + 10 * log10f(power + 1e-6f);
    }
    p.add(db, N, centre, 40, now += 80, clipped);
  }
}
static Signal quiet = [](float, int) { return 0.f; };
static Signal upload(float from, float to, float power, int every) {
  return [=](float f, int k) { return f >= from && f < to && k % every == 0 ? power : 0.f; };
}
static void show(const char *what, const PhoneActivity &p) {
  printf("%-34s", what);
  for (int c = 0; c < PHONE_CARRIERS; c++) {
    PhoneStatus s = p.status(c);
    printf("  %s %3.0f%% (%d, %d wide)", phoneCarrierName(c), 100 * s.busy, s.mhz, s.width);
  }
  puts("");
}

int main() {
  const int PASS = 42;
  PhoneActivity p;
  for (int city = 0; city < PHONE_CITIES; city++) {
    bool band[PHONE_CARRIERS][2] = {};
    for (int m = 1920; m < 1980; m++) { int c = phoneCarrierAt(city, m + .5f); assert(c >= 0); band[c][0] = true; }
    for (int m = 2510; m < 2570; m++) { int c = phoneCarrierAt(city, m + .5f); assert(c >= 0); band[c][1] = true; }
    assert(band[0][0] && band[1][0] && band[2][0] && band[0][1] && band[1][1] && !band[2][1]);
    assert(phoneCarrierAt(city, 1919) < 0 && phoneCarrierAt(city, 1980) < 0 && phoneCarrierAt(city, 2570) < 0);
  }

  // Noise, the board's lines and the centre spike must never count.
  p.begin(PHONE_HOBART);
  assert(p.status(0).level == PHONE_LEARNING);
  run(p, 400 * PASS, quiet);
  show("nothing, 400 passes", p);
  for (int c = 0; c < 3; c++) assert(p.status(c).level == PHONE_QUIET && p.status(c).mhz == 0);

  // An upload on each carrier shows on that one only.
  struct { int carrier; float from, to; } where[] = {{0, 1922, 1932}, {1, 1945, 1955}, {2, 1966, 1976}, {0, 2520, 2530}, {1, 2562, 2566}};
  for (auto &w : where) {
    p.begin(PHONE_HOBART);
    run(p, 4 * PASS, quiet);
    run(p, 8 * PASS, upload(w.from, w.to, 100, 1));
    show("upload", p);
    for (int c = 0; c < 3; c++) assert((p.status(c).mhz != 0) == (c == w.carrier));
    PhoneStatus s = p.status(w.carrier);
    assert(s.level == PHONE_BUSY && s.mhz >= w.from && s.mhz < w.to && s.strength > 12);
    run(p, 9 * PASS, quiet);
    assert(p.status(w.carrier).level == PHONE_QUIET);
  }

  // Small occasional bursts, 1 MHz wide and 10 dB up.
  p.begin(PHONE_HOBART);
  run(p, 4 * PASS, quiet);
  run(p, 20 * PASS, upload(1948, 1949, 10, 7));
  show("light use", p);
  assert(p.status(1).mhz == 1948 && p.status(1).level == PHONE_SOME && !p.status(0).mhz && !p.status(2).mhz);

  // Switched on in the middle of an upload that comes and goes.
  p.begin(PHONE_HOBART);
  run(p, 30 * PASS, upload(1962, 1978, 100, 2));
  show("started mid upload", p);
  assert(p.status(2).busy > 0.3f);

  // Ten minutes of solid upload isn't mistaken for background.
  p.begin(PHONE_HOBART);
  run(p, 4 * PASS, quiet);
  run(p, 180 * PASS, upload(1941, 1959, 100, 1));
  show("10 minute upload", p);
  assert(p.status(1).busy > 0.25f);

  // Counting: separate blocks at once are separate phones. Everything else must stay at one.
  struct { const char *what; int expect; Signal signal; bool clipped; } crowd[] = {
      {"one narrow", 1, upload(1943, 1945, 100, 1), false},
      {"one wide", 1, upload(1941, 1959, 100, 1), false},
      {"one wide and weak", 1, upload(1941, 1959, 7, 1), false},
      {"two", 2, [](float f, int) { return (f > 1942 && f < 1944) || (f > 1953 && f < 1955) ? 60.f : 0.f; }, false},
      {"two, 12 dB apart, now and then", 2, [](float f, int k) { return k % 3 ? 0.f : f > 1942 && f < 1944 ? 300.f : f > 1952 && f < 1954 ? 20.f : 0.f; }, false},
      {"three", 3, [](float f, int) { return (f > 1941 && f < 1943) || (f > 1946 && f < 1948) || (f > 1954 && f < 1957) ? 60.f : 0.f; }, false},
      {"two taking turns", 1, [](float f, int k) { return k % 2 ? (f > 1942 && f < 1944 ? 60.f : 0.f) : (f > 1953 && f < 1955 ? 60.f : 0.f); }, false},
      {"strong with its reflection", 1, [](float f, int) { return f > 1942 && f < 1944 ? 20000.f : f > 1956 && f < 1958 ? 400.f : 0.f; }, false},
      {"overloaded", 1, [](float f, int) { return (f > 1942 && f < 1944) || (f > 1953 && f < 1955) ? 60.f : 0.f; }, true},
  };
  for (auto &w : crowd) {
    p.begin(PHONE_HOBART);
    run(p, 4 * PASS, quiet);
    assert(p.status(1).atLeast == 0);
    int most = 0;
    for (int i = 0; i < 100; i++) { run(p, PASS, w.signal, w.clipped); int n = p.status(1).atLeast; if (n > most) most = n; }
    printf("count: %-32s at least %d\n", w.what, most);
    assert(most == w.expect && !p.status(0).atLeast && !p.status(2).atLeast);
    run(p, 12 * PASS, quiet);
    assert(p.status(1).atLeast == 0);
  }

  // Starting up quietly 2,000 times: how often does it show a phone that isn't there?
  int flukes = 0;
  for (int i = 0; i < 2000; i++) {
    p.begin(PHONE_HOBART);
    run(p, 6 * PASS, quiet);
    for (int c = 0; c < 3; c++) flukes += p.status(c).atLeast > 0;
  }
  printf("false phones at start-up: %d in 2000\n", flukes);
  assert(flukes <= 10);

  // Same frequency, different city, different carrier. Clipping is reported.
  p.begin(PHONE_SYDNEY_MELBOURNE);
  run(p, 4 * PASS, quiet);
  assert(!p.overloaded(now));
  run(p, 4 * PASS, upload(1922, 1932, 100, 1), true);
  assert(p.status(PHONE_VODAFONE).mhz && !p.status(PHONE_TELSTRA).mhz && p.overloaded(now));
  assert(!p.overloaded(now + 6000));

  // Found on the board: a strong burst comes back about 30 dB weaker the same distance on the other
  // side of the tuned frequency. That copy is not a burst on whoever owns that side.
  p.begin(PHONE_SYDNEY_MELBOURNE);
  run(p, 4 * PASS, quiet);
  {
    Signal burst = [](float f, int) { return f > 1920.3f && f < 1922 ? 20000.f : 0.f; };
    Signal withMirror = [&](float f, int k) { return burst(f, k) + burst(2 * p.tuneMhz() - f, k) / 700; };
    run(p, 8 * PASS, withMirror);
  }
  show("Vodafone with its mirror on Telstra", p);
  assert(p.status(PHONE_VODAFONE).level == PHONE_BUSY && !p.status(PHONE_TELSTRA).mhz);

  // Also found on the board: a phone's control messages sit at both outer edges of its carrier at once
  // (Vodafone's 1920-1935 in Sydney and Melbourne). That is one phone, not two.
  p.begin(PHONE_SYDNEY_MELBOURNE);
  run(p, 4 * PASS, quiet);
  {
    int most = 0;
    for (int i = 0; i < 40; i++) {
      run(p, PASS, [](float f, int) { return (f > 1920.3f && f < 1920.9f) || (f > 1934.1f && f < 1934.9f) ? 300.f : 0.f; });
      most = std::max(most, p.status(PHONE_VODAFONE).atLeast);
    }
    printf("count: %-32s at least %d\n", "both edges of one carrier", most);
    assert(most == 1);
  }

  // Also found on the board: a wide upload spills past the edge of its block, about 27 dB down. That
  // is not the neighbour busy. A neighbour less than 20 dB down still is.
  p.begin(PHONE_SYDNEY_MELBOURNE);
  run(p, 4 * PASS, quiet);
  run(p, 8 * PASS, [](float f, int) { return f > 1926 && f < 1935 ? 30000.f : f >= 1935 && f < 1940 ? 60.f : 0.f; });
  show("Vodafone spilling into Telstra", p);
  assert(p.status(PHONE_VODAFONE).level == PHONE_BUSY && !p.status(PHONE_TELSTRA).mhz);
  p.begin(PHONE_SYDNEY_MELBOURNE);
  run(p, 4 * PASS, quiet);
  run(p, 8 * PASS, [](float f, int) { return f > 1926 && f < 1933 ? 30000.f : f > 1936 && f < 1938 ? 1000.f : 0.f; });
  show("Vodafone, and Telstra 15 dB down", p);
  assert(p.status(PHONE_VODAFONE).level == PHONE_BUSY && p.status(PHONE_TELSTRA).level == PHONE_BUSY);

  // A snapshot from the wrong frequency is ignored.
  float db[N] = {};
  assert(p.add(db, N, p.tuneMhz() + 20, 40, now, false));
  puts("all passed");
}
