// GPL-3.0. The pages that listen in their own way: 5G cells, Starlink, phones nearby, and the test of
// every frequency. The first three follow tower-compare (firmware/src/main.cpp); the test is this board's.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
extern "C" {
#include "console.h"
#include "esp_timer.h"
#include "receiver.h"
#include "scan.h"
#include "spectrum.h"
#include "towerlog.h"
#include "ui.h"
}
#include "nr.h"
#include "phones.h"
#include "places.h"
#include "scan_core.h"
#include "starlink.h"
#include "tuned.h"

namespace {

const int BINS = SPECTRUM_BINS, FFTS = RECEIVER_MAX_SAMPLES / SPECTRUM_BINS;
const int64_t SECOND = 1000000;

float *mean, *mean2;                          // BINS each, on the heap
uint32_t *bins;

int64_t seconds() { return now_us() / SECOND; }

// The mean spectrum of some snapshots at mhz. False if a key waits or nothing was captured.
bool listen(unsigned mhz, receiver_rate_t rate, int snapshots, float *out) {
  if (!receiver_tune(mhz)) return false;
  std::fill(out, out + BINS, 0.0f);
  int got = 0;
  for (int s = 0; s < snapshots; s++) {
    if (poll_inputs()) return false;
    int64_t at;
    const uint32_t *smp = grab(rate, 0, &at);
    if (!smp) continue;
    for (int f = 0; f < FFTS; f++) {
      spectrum_power(smp + f * BINS, !got && !f, bins);
      for (int b = 0; b < BINS; b++) out[b] += (float)bins[b];
    }
    got++;
  }
  for (int b = 0; b < BINS; b++) out[b] /= std::max(got, 1) * FFTS;
  return got > 0;
}

// The median bin between two offsets from the tuned frequency, in dBFS, leaving out its spike.
float median_level(const float *spectrum, float from, float to, float span) {
  float v[BINS];                              // 2 KB of a 10 KB stack
  int n = 0;
  for (int b = 0; b < BINS; b++) {
    const float f = (b - BINS / 2) * span / BINS;
    if (f >= from && f <= to && fabsf(f) > 0.3f) v[n++] = spectrum[b];
  }
  if (!n) return -110;
  std::nth_element(v, v + n / 2, v + n);
  return spectrum_dbfs(v[n / 2]);
}

// The quietest of three frequencies that no carrier uses, at the gain in use.
bool quiet_level(receiver_rate_t rate, float *noise) {
  float least = 0;
  for (unsigned mhz : {2230u, 2265u, 2720u}) {
    if (!listen(mhz, rate, 3, mean)) return false;
    least = std::min(least, median_level(mean, -6, 6, rate == RECEIVER_40_MSPS ? 40 : 16));
  }
  *noise = least;
  return true;
}

// ---- 5G -------------------------------------------------------------------------------------
struct nr_heard_t { int carrier, band, khz, id; float snr, db; int hits; int64_t last_us, frame_us, logged_us; };
const int MAX_NR = 24, NR_LOOKS = 27, NR_STEP = 750;      // between them these cover the 20 ms
const float NR_LEVEL = 3;                     // dB: a block weaker than this is not searched
nr_heard_t nrs[MAX_NR];
int nnr, nr_block, nr_passes;
bool nr_swept;
int nr_ms;                                    // what the last look took

void hear_nr(const Block &b, const NrCell &c, int64_t at) {
  const float db = c.dbfs - (noise_db + 10 * log10f(1.905f / 16 * BINS / 1.5f));
  const int64_t frame = at + (int64_t)c.at;
  int hit = -1;
  for (int i = 0; i < nnr; i++)
    if (nrs[i].id == c.id && nrs[i].khz == c.khz) hit = i;
  if (hit < 0) {
    if (nnr == MAX_NR) {
      hit = 0;
      for (int i = 1; i < nnr; i++)
        if ((nrs[i].hits < 2) != (nrs[hit].hits < 2) ? nrs[i].hits < 2 : nrs[i].last_us < nrs[hit].last_us) hit = i;
    } else hit = nnr++;
    nrs[hit] = {b.carrier, b.band, c.khz, c.id, c.snr, db, 0, 0, 0, 0};
  }
  nr_heard_t &h = nrs[hit];
  h.hits++;
  h.snr += (c.snr - h.snr) / std::min(h.hits, 6);
  h.db += (db - h.db) / std::min(h.hits, 6);
  h.last_us = at;
  h.frame_us = frame;
  console_logf("NR %s %.2f %d snr=%.1f %.1f dB hits=%d", CARRIER_NAMES[h.carrier], h.khz / 1000.0f, h.id, c.snr, db, h.hits);
  if (h.hits >= 2 && (!h.logged_us || at - h.logged_us >= LOG_EVERY_US)) {
    h.logged_us = at;
    log_push(make_rec(TOWERLOG_TYPE_NR, h.carrier, h.khz, (uint16_t)h.id, h.snr, h.db, -1, (uint16_t)std::min(h.hits, 65535)));
  }
}

// One snapshot, searched from from_khz to to_khz. False if a key waits.
bool look_nr(const Block &b, unsigned mhz, int from_khz, int to_khz, int64_t when) {
  static NrCell found[6];
  int64_t at;
  const uint32_t *smp = grab(RECEIVER_16_MSPS, when, &at);
  if (smp) {
    const int64_t t0 = now_us();
    const int n = nrFind(smp, mhz, from_khz, to_khz, ppm, found, 6, stop_cb);
    nr_ms = (int)((now_us() - t0) / 1000);
    for (int i = 0; i < n; i++) hear_nr(b, found[i], at);
  }
  return !poll_inputs();
}

// ---- Starlink -------------------------------------------------------------------------------
const float SKY_CLEAR = 3;                    // dB above noise that counts as a signal
const int MAX_SKY = 8, STAR_LOOKS = 7;
const int16_t NO_LEVEL = INT16_MIN;
StarlinkLog *pass_log;
int16_t star_levels[STARLINK_CARRIERS][SCAN_HISTORY];     // tenths of a dB, newest first
cell_t sky[MAX_SKY];                          // these move, so they say nothing of the crystal
int nsky;
float star_noise;                             // dBFS in one bin at 40 MS/s
int64_t star_noise_us;

void hear_sky(uint32_t khz, const LteCell &f, int64_t at) {
  const float db = f.dbfs - (star_noise + 10 * log10f(0.93f / 40 * BINS / 1.5f));
  const float shift = f.offsetHz - ppm * 1e-3f * khz;
  console_logf("SKY %.1f %d shift %.0f Hz, crystal %.2f ppm, %.1f dB", khz / 1000.0f, f.id, shift, ppm, db);
  int hit = -1;
  for (int i = 0; i < nsky; i++)
    if (sky[i].id == f.id && sky[i].khz == khz) hit = i;
  if (hit < 0) {
    if (nsky == MAX_SKY) {
      hit = 0;
      for (int i = 1; i < nsky; i++)
        if (sky[i].last_us < sky[hit].last_us) hit = i;
    } else hit = nsky++;
    sky[hit] = {};
    sky[hit].carrier = TELSTRA;
    sky[hit].khz = khz;
    sky[hit].id = f.id;
  }
  cell_t &c = sky[hit];
  if (now_us() - c.last_us > 120 * SECOND) {  // another pass: a new satellite may use the same ID
    c.hits = c.width_tries = c.net_tries = c.net_count = 0;
    c.info = {};
  }
  c.hits++;
  c.snr = f.snr;
  c.peak = db;
  c.last_us = at;
  c.sync_us = at + lroundf(f.at);
  c.frame_us = c.sync_us + (f.second ? 5000 : 0);
  c.offset_hz = f.offsetHz;
  c.confirmed = c.hits >= 2;
  if (c.confirmed && at - c.logged_us >= 2 * SECOND) {     // often, as the shift says which satellite it is
    c.logged_us = at;
    log_push(make_rec(TOWERLOG_TYPE_SKY, c.carrier, khz, (uint16_t)c.id, shift / 100, db, c.net_count ? c.net[0].network : -1,
                      (uint16_t)std::min(c.hits, 65535)));
  }
}

// ---- phones nearby --------------------------------------------------------------------------
PhoneActivity *phones;
int64_t phones_logged_us;

PhoneCity phone_city() {
  static const PhoneCity CITY[] = {PHONE_HOBART, PHONE_SYDNEY_MELBOURNE, PHONE_BRISBANE, PHONE_PERTH_ADELAIDE,
                                   PHONE_PERTH_ADELAIDE, PHONE_CANBERRA, PHONE_DARWIN};
  static_assert(sizeof CITY / sizeof CITY[0] == PLACE_COUNT, "a phone city for every place");
  return CITY[city];
}

// ---- the test of every frequency ------------------------------------------------------------
// Every block that the three carriers hold for towers in Sydney, as far as ACMA's public pages say. Who
// holds which part of 850, 900 and 3500 is not known here, so those carry no name.
enum Search { LTE_FDD, LTE_TDD, LEVEL_ONLY };
struct TestBlock { const char *band; int from, to, carrier; Search search; };
const TestBlock TESTS[] = {
  {"700", 758, 768, OPTUS, LTE_FDD}, {"700", 768, 788, TELSTRA, LTE_FDD}, {"700", 788, 803, VODAFONE, LTE_FDD},
  {"850", 854, 890, -1, LTE_FDD}, {"900", 935, 960, -1, LTE_FDD},
  {"1800", 1805, 1820, TELSTRA, LTE_FDD}, {"1800", 1820, 1850, VODAFONE, LTE_FDD}, {"1800", 1850, 1865, OPTUS, LTE_FDD},
  {"2100", 2110, 2125, VODAFONE, LTE_FDD}, {"2100", 2125, 2130, TELSTRA, LTE_FDD}, {"2100", 2130, 2150, OPTUS, LTE_FDD},
  {"2100", 2150, 2160, TELSTRA, LTE_FDD}, {"2100", 2160, 2170, VODAFONE, LTE_FDD},
  {"2300", 2302, 2400, OPTUS, LTE_TDD},
  {"2600", 2620, 2670, TELSTRA, LTE_FDD}, {"2600", 2670, 2690, OPTUS, LTE_FDD},
  {"3500", 3400, 3800, -1, LEVEL_ONLY},       // 5G only, in a form that nr.h does not read
};
const int TEST_COUNT = sizeof TESTS / sizeof TESTS[0], TEST_1800 = 5, TEST_2300 = 13;
static_assert(TEST_COUNT <= SCAN_MAX_TESTS, "every test needs a row");
const int SLICE = 30, TEST_PHASES = 6;        // channel centres a visit, and snapshots that cover the 5 ms
const int PART_KHZ = 10000;                   // as much of a block as one tuned frequency reaches

struct test_state_t { bool done; float db; scan_tuned_t tuned; int cells, id, khz; float snr; int cursor; int64_t logged_us; };
test_state_t tests[TEST_COUNT];
int test_running = -1, test_visits;
int test_other = TEST_2300 + 1;                // 2600 first, and then the ones that may upset the radio
float test_noise;
int lines_seen;                               // of 3 frequencies where the radio is known to work

// Channel centres are on multiples of 100 kHz. Narrow channels near the edges are left out.
struct Raster { int first, count, part_count; };
Raster raster(const TestBlock &b) {
  const int first = b.from * 1000 + 2500, last = b.to * 1000 - 2500, count = (last - first) / 100 + 1;
  return {first, count, (last - first + PART_KHZ) / PART_KHZ};
}

// Tunes either side of a multiple of 40 MHz and looks for the crystal's line to move (tuned.h).
bool line_moves(int from, int to, bool *moves) {
  int line;
  const int side = tunedLineFor(from, to, &line);
  if (!listen(line + 4 * side, RECEIVER_16_MSPS, 4, mean) || !listen(line + 6 * side, RECEIVER_16_MSPS, 4, mean2)) return false;
  *moves = tunedMoved(mean, mean2, side);
  console_logf("LINE %d MHz from %d: %.1f dB, from %d: %.1f dB, %s", line, line + 4 * side, tunedLine(mean, -4.0f * side), line + 6 * side,
               tunedLine(mean2, -6.0f * side), *moves ? "moves" : "not seen to move");
  return true;
}

// A cell found once counts only if aimed snapshots find it again, in step, from two tuned frequencies: if
// the radio were not where it was told, the cell would not stay at the same frequency.
bool test_confirm(const TestBlock &b, int khz, const LteCell &first, int64_t at) {
  int64_t sync = at + lroundf(first.at);
  for (int mhz : {(khz + 500) / 1000 + 1, (khz + 500) / 1000 - 2}) {
    if (!receiver_tune(mhz)) return false;
    receiver_prepare();
    int hits = 0;
    for (int s = 0; s < 4; s++) {
      if (poll_inputs()) return false;
      int64_t when;
      const uint32_t *smp = grab(RECEIVER_16_MSPS, coming_time(sync - 300, 5000), &when);
      if (!smp) continue;
      LteCell found[3];
      LteOptions options;
      options.stop = stop_cb;
      options.tdd = b.search == LTE_TDD;
      const int n = lteSearch(smp, khz * 1000.0f - mhz * 1e6f, ppm * 1e-3f * khz, 8000, found, options);
      for (int i = 0; i < n; i++)
        if (found[i].id == first.id && in_step(sync, when + lroundf(found[i].at))) {
          sync = when + lroundf(found[i].at);
          hits++;
        }
    }
    if (hits < 2) return false;
  }
  return true;
}

// Searches the next few channel centres of a block. False if a key waits.
bool test_cells(int index) {
  const TestBlock &b = TESTS[index];
  test_state_t &t = tests[index];
  const Raster r = raster(b);
  const int per_part = PART_KHZ / 100;
  const int start = t.cursor, end = std::min({start + SLICE, r.count, (start / per_part + 1) * per_part});
  const int part = r.first + start / per_part * PART_KHZ;
  const unsigned mhz = tunable((std::min(part + PART_KHZ, r.first + (r.count - 1) * 100) + part) / 2000 + 1);
  if (!receiver_tune(mhz)) return true;
  receiver_prepare();
  LteOptions options;
  options.stop = stop_cb;
  options.tdd = b.search == LTE_TDD;
  const int64_t began = now_us() + 3000;
  for (int s = 0; s < TEST_PHASES; s++) {
    if (poll_inputs()) return false;
    int64_t at;
    const uint32_t *smp = grab(RECEIVER_16_MSPS, coming_time(began + s * 5000 / TEST_PHASES, 5000), &at);
    if (!smp) continue;
    for (int i = start; i < end; i++) {
      const int khz = r.first + i * 100;
      LteCell found[3];
      const int n = lteSearch(smp, khz * 1000.0f - mhz * 1e6f, ppm * 1e-3f * khz, 8000, found, options);
      if (poll_inputs()) return false;
      if (!n) continue;
      const LteCell c = found[0];
      const bool sure = test_confirm(b, khz, c, at);
      if (poll_inputs()) return false;
      console_logf("TESTCELL %.1f %d snr=%.1f %s", khz / 1000.0f, c.id, c.snr, sure ? "repeats from two tunings" : "not repeated");
      // A strong cell also shows, more weakly and with a wrong ID, a few hundred kHz to either side.
      const bool beside = t.cells && abs(t.khz - khz) < 1000;
      if (sure && !(beside && c.snr <= t.snr)) {
        if (!beside || t.khz != khz || t.id != c.id) {
          t.cells += !beside;
          log_push(make_rec(TOWERLOG_TYPE_TEST_CELL, b.carrier < 0 ? 255 : b.carrier, khz, (uint16_t)c.id, c.snr, c.dbfs, -1, 0));
        }
        t.tuned = TUNED_PROVEN;
        t.id = c.id;
        t.khz = khz;
        t.snr = c.snr;
      }
      receiver_tune(mhz);                     // the samples are gone: on with the next snapshot
      receiver_prepare();
      break;
    }
  }
  t.cursor = end >= r.count ? 0 : end;
  return !poll_inputs();
}

void log_test(int index, int verdict) {
  const TestBlock &b = TESTS[index];
  log_push(make_rec(TOWERLOG_TYPE_TEST, b.carrier < 0 ? 255 : b.carrier, (b.from + b.to) * 500, TOWERLOG_NO_ID, NAN,
                    tests[index].done ? tests[index].db : 0, verdict, (uint16_t)tests[index].cells));
  // make_rec caps busy at 100, which the verdicts stay under; -1 is stored as 255: about to try.
}

}  // namespace

bool modes_begin() {
  mean = (float *)malloc(BINS * sizeof(float));
  mean2 = (float *)malloc(BINS * sizeof(float));
  bins = (uint32_t *)malloc(BINS * sizeof(uint32_t));
  phones = new (std::nothrow) PhoneActivity;
  pass_log = new (std::nothrow) StarlinkLog;
  for (auto &channel : star_levels) std::fill(channel, channel + SCAN_HISTORY, NO_LEVEL);
  if (!mean || !mean2 || !bins || !phones || !pass_log) return false;
  phones->begin(phone_city());
  if (!nrBegin()) console_logf("WARN no memory for the 5G search");
  return true;
}

// Looks again at the cells found so far, then searches one more block.
void modes_nr(bool fresh) {
  const Place &p = PLACES[city];
  if (fresh || !nr_swept) {
    ui_redraw();
    nr_swept = strength_sweep();
    if (!nr_swept) return;
  }
  if (nr_block >= p.count) nr_block = 0;
  for (int i = 0; i < nnr; i++) {
    const nr_heard_t h = nrs[i];
    if (now_us() - h.last_us > (h.hits < 2 ? 60 : 600) * SECOND) continue;
    Block b = {(Carrier)h.carrier, h.band, 0, 0, 0};
    const unsigned mhz = h.khz / 1000 + 2;
    set_progress("5G again %.2f MHz", h.khz / 1000.0f);
    receiver_tune(mhz);
    receiver_prepare();
    for (int t = 0; t < 2; t++)
      if (!look_nr(b, mhz, h.khz, h.khz, coming_time(h.frame_us - 300, 20000))) return;
  }
  int tried = 0;
  while (tried < p.count && block_level(nr_block) < NR_LEVEL) {
    tried++;
    if (++nr_block >= p.count) nr_block = 0, nr_passes++;
  }
  if (tried == p.count) {                     // nothing strong enough anywhere: measure again
    set_progress("5G: all blocks too weak");
    ui_redraw();
    nr_swept = strength_sweep();
    return;
  }
  // The signals are 1.9 MHz wide, so their middle is at least 1 MHz inside the block.
  const Block &b = p.blocks[nr_block];
  const int from = b.from * 1000 + 1000, to = b.to * 1000 - 1000, parts = to - from > 13000 ? 2 : 1;
  for (int part = 0; part < parts; part++) {
    const int low = from + (to - from) * part / parts, high = from + (to - from) * (part + 1) / parts;
    const unsigned mhz = (low + high) / 2000;
    set_progress("5G %d/%d %u MHz", nr_block + 1, p.count, mhz);
    ui_redraw();
    receiver_tune(mhz);
    receiver_prepare();
    const int64_t first = now_us();
    for (int s = 0; s < NR_LOOKS; s++)
      if (!look_nr(b, mhz, low, high, coming_time(first + s * NR_STEP, 20000))) return;
    console_logf("NRTIMING %u MHz, %d ms a look", mhz, nr_ms);
  }
  if (++nr_block >= p.count) nr_block = 0, nr_passes++;
  ui_redraw();
}

// One measurement of both channels, and a search of them: a pass may last only 20 seconds.
void modes_starlink(bool fresh) {
  if (fresh || now_us() - star_noise_us > 30 * SECOND) {
    set_progress("measuring noise");
    if (fresh) ui_redraw();
    if (!quiet_level(RECEIVER_40_MSPS, &star_noise)) return;
    star_noise_us = now_us();
  }
  const Place &p = PLACES[city];
  const bool towers = std::any_of(p.blocks, p.blocks + p.count, [](const Block &b) { return b.from == 2620; });
  set_progress(towers ? "towers use this too" : "listening");
  // The middle one of several snapshots, so a burst during a few of them doesn't show.
  float level[STARLINK_CARRIERS][STAR_LOOKS], strength[STARLINK_CARRIERS], most = -100;
  int count = 0;
  for (int s = 0; s < STAR_LOOKS; s++) {
    if (!listen(STARLINK_MHZ, RECEIVER_40_MSPS, 1, mean)) {
      if (poll_inputs()) return;
      continue;
    }
    for (int c = 0; c < STARLINK_CARRIERS; c++) level[c][count] = starlinkStrength(mean, star_noise, STARLINK_KHZ[c]);
    count++;
  }
  if (!count) return;
  for (int c = 0; c < STARLINK_CARRIERS; c++) {
    std::nth_element(level[c], level[c] + count / 2, level[c] + count);
    strength[c] = level[c][count / 2];
    most = std::max(most, strength[c]);
    pass_log->look(c, strength[c], strength[c] >= SKY_CLEAR, seconds());
    memmove(star_levels[c] + 1, star_levels[c], (SCAN_HISTORY - 1) * sizeof star_levels[c][0]);
    star_levels[c][0] = (int16_t)lroundf(std::clamp(strength[c], -100.0f, 100.0f) * 10);
  }
  ui_redraw();
  LteOptions options;
  options.stop = stop_cb;
  for (int c = 0; c < STARLINK_CARRIERS; c++) {
    // The decoder may hear what the spectrum can't show, so with neither clear it tries both.
    if (most >= SKY_CLEAR && strength[c] < SKY_CLEAR) continue;
    // Tuned below it: further from Telstra's strong carriers above, and with the spike off its middle.
    const int khz = STARLINK_KHZ[c];
    const unsigned mhz = khz / 1000 - 2;
    receiver_tune(mhz);
    receiver_prepare();
    const int64_t first = now_us() + 3000;
    for (int s = 0; s < 6; s++) {
      if (poll_inputs()) return;
      int64_t at;
      const uint32_t *smp = grab(RECEIVER_16_MSPS, coming_time(first + s * 5000 / 6, 5000), &at);
      if (!smp) continue;
      LteCell found[3];
      const int n = lteSearch(smp, khz * 1000.0f - mhz * 1e6f, ppm * 1e-3f * khz, STARLINK_WITHIN_HZ, found, options);
      for (int i = 0; i < n; i++) hear_sky(khz, found[i], at);
    }
    if (!aim_cells(sky, nsky, mhz, true) || !read_networks(sky, nsky, mhz, true)) return;
  }
  for (int i = 0; i < nsky; i++)
    if (sky[i].confirmed && now_us() - sky[i].last_us < 4 * SECOND)
      pass_log->cell(sky[i].khz, sky[i].id, sky[i].peak, sky[i].offset_hz - ppm * 1e-3f * sky[i].khz, seconds());
  static int64_t said;
  if (now_us() - said > 10 * SECOND) {
    said = now_us();
    console_logf("STARLINK %.1f and %.1f dB, %d cells", strength[0], strength[1], nsky);
  }
}

// One hop across the phones' own frequencies (phones.h). It has its own fixed gain, the middle of the
// range, as a gain that moves would look like bursts; the scan's is put back after.
void modes_phones(bool fresh) {
  if (fresh) {
    phones->begin(phone_city());
    set_progress("learning the background");
    ui_redraw();
  }
  receiver_gain_manual(receiver_gain_max() / 2);
  const unsigned mhz = phones->tuneMhz(), n = FFTS * BINS;
  const int passes = phones->passes();
  receiver_tune(mhz);
  receiver_prepare();
  int64_t at, took = 0;
  receiver_capture_at(n, RECEIVER_40_MSPS, 0, &at);        // the first after a retune is thrown away
  for (bool first = true, next = false; !next && !poll_inputs();) {
    const uint32_t *s = receiver_capture_at(n, RECEIVER_40_MSPS, 0, &at);
    took = now_us() - at;
    if (!s) continue;
    bool clipped = false;
    for (unsigned i = 0; i < n && !clipped; i++) clipped = std::max(abs(receiver_i(s[i])), abs(receiver_q(s[i]))) >= 511;
    std::fill(mean, mean + BINS, 0.0f);
    for (int f = 0; f < FFTS; f++) {
      spectrum_power(s + f * BINS, first, bins);
      first = false;
      for (int b = 0; b < BINS; b++) mean[b] += (float)bins[b] / FFTS;
    }
    for (int b = 0; b < BINS; b++) mean[b] = spectrum_dbfs(mean[b]);
    next = phones->add(mean, BINS, mhz, 40, (uint32_t)(now_us() / 1000), clipped);
  }
  receiver_gain_manual(gain);
  if (poll_inputs() || phones->passes() == passes) return;
  set_progress("pass %d", phones->passes());
  ui_redraw();
  if (phones->passes() % 10 == 1) console_logf("PHONES pass %d, a snapshot took %d us", phones->passes(), (int)took);
  if (now_us() - phones_logged_us < LOG_EVERY_US || phones->passes() < 5) return;
  phones_logged_us = now_us();
  for (int c = 0; c < PHONE_CARRIERS; c++) {
    const PhoneStatus s = phones->status(c);
    if (s.level == PHONE_LEARNING) continue;
    log_push(make_rec(TOWERLOG_TYPE_PHONES, c, s.mhz * 1000, TOWERLOG_NO_ID, NAN, s.strength, (int)lroundf(s.busy * 100), (uint16_t)s.atLeast));
  }
}

// One visit to one block: how strong, whether the radio followed, and a search of some channel centres.
// Every other visit is to 1805-1820 or 2300, where nobody has yet tried this radio and it might work.
void modes_test(bool fresh) {
  if (fresh || test_visits % 16 == 0) {
    set_progress("test: checking the radio");
    ui_redraw();
    if (!quiet_level(RECEIVER_16_MSPS, &test_noise)) return;
    lines_seen = 0;
    for (int line : {1840, 2160, 2640}) {
      bool moves;
      if (!line_moves(line - 3, line + 15, &moves)) return;
      lines_seen += moves;
    }
    console_logf("TEST noise %.1f dBFS, the crystal's line moves at %d of 3 good frequencies", test_noise, lines_seen);
  }
  int index;
  if (test_visits % 2 == 0) index = test_visits % 4 ? TEST_2300 : TEST_1800;
  else {
    while (test_other == TEST_1800 || test_other == TEST_2300) test_other = (test_other + 1) % TEST_COUNT;
    index = test_other;
  }
  const TestBlock &b = TESTS[index];
  test_state_t &t = tests[index];
  test_running = index;
  set_progress("test %d-%d MHz", b.from, b.to);
  ui_redraw();
  if (!t.done) {                              // first, so the log shows where it was if this crashes the radio
    log_test(index, -1);
    log_flush();
  }
  // The strongest of a few places across the block.
  const int width = b.to - b.from, places = std::clamp(width / 12 + 1, 1, 8);
  float db = -100;
  for (int i = 0; i < places; i++) {
    const int mhz = tunable(b.from + width * (2 * i + 1) / (2 * places));
    if (!listen(mhz, RECEIVER_16_MSPS, 3, mean)) {
      test_running = -1;
      if (poll_inputs()) return;
      continue;
    }
    const float from = std::max((float)(b.from - mhz) + 0.6f, -6.0f), to = std::min((float)(b.to - mhz) - 0.6f, 6.0f);
    db = std::max(db, median_level(mean, from, to, 16) - test_noise);
  }
  bool moves = false;
  if (!line_moves(b.from, b.to, &moves)) {
    test_running = -1;
    return;
  }
  const scan_tuned_t was = t.tuned;
  if (t.tuned != TUNED_PROVEN && (moves || t.tuned != TUNED_LIKELY))
    // 1805-1820 is heard from 1815, where no line is near enough, so there only a cell can tell.
    t.tuned = moves ? TUNED_LIKELY : lines_seen >= 2 && index != TEST_1800 ? TUNED_NO : TUNED_UNKNOWN;
  const bool first = !t.done;
  t.db = db;
  t.done = true;
  ui_redraw();
  const bool finished = b.search == LEVEL_ONLY || test_cells(index);
  console_logf("TEST %d-%d: %.1f dB, %s, %d cells, channel %d of %d", b.from, b.to, db,
               t.tuned == TUNED_PROVEN ? "proven" : t.tuned == TUNED_LIKELY ? "likely" : t.tuned == TUNED_NO ? "no sign" : "unknown",
               t.cells, t.cursor, raster(b).count);
  if (first || t.tuned != was || now_us() - t.logged_us >= 30 * 60 * SECOND) {
    t.logged_us = now_us();
    log_test(index, t.tuned);
  }
  test_running = -1;
  if (!finished) return;
  if (test_visits++ % 2) test_other = (test_other + 1) % TEST_COUNT;
  ui_redraw();
}

int scan_nr(scan_nr_t *out, int max) {
  int n = 0;
  for (int i = 0; i < nnr && n < max; i++)
    if (nrs[i].hits >= 2)
      out[n++] = {nrs[i].carrier, nrs[i].band, nrs[i].khz, nrs[i].id, nrs[i].snr, nrs[i].db, (int)((now_us() - nrs[i].last_us) / SECOND)};
  std::sort(out, out + n, [](const scan_nr_t &a, const scan_nr_t &b) { return a.khz != b.khz ? a.khz < b.khz : a.id < b.id; });
  return n;
}

int scan_passes(scan_pass_t *out, int max) {
  int n = 0;
  for (bool decoded : {true, false})          // the decoded ones first
    for (const StarlinkPass &p : pass_log->passes) {
      if ((p.id >= 0) != decoded || n >= max) continue;
      out[n] = {(int)(seconds() - p.last), (int)(p.last - p.first), p.khz, p.id, p.peak, p.shiftHz / 1000, 0, 0, 0};
      for (int i = 0; i < nsky; i++)
        if (sky[i].id == p.id && (int)sky[i].khz == p.khz && sky[i].net_count) {
          out[n].country = sky[i].net[0].country;
          out[n].network = sky[i].net[0].network;
          out[n].digits = sky[i].net[0].digits;
        }
      n++;
    }
  return n;
}

bool scan_star_level(int channel, int age, float *db) {
  if (channel < 0 || channel >= STARLINK_CARRIERS || age < 0 || age >= SCAN_HISTORY || star_levels[channel][age] == NO_LEVEL) return false;
  *db = star_levels[channel][age] / 10.0f;
  return true;
}

scan_phone_t scan_phone(int carrier) {
  const PhoneStatus s = phones->status(carrier);
  const int age = s.mhz ? (int)(((uint32_t)(now_us() / 1000) - s.heardMs) / 1000) : 0;
  return {(int)s.level, s.busy, s.strength, s.mhz, age, s.atLeast};
}

int scan_phone_history(int carrier, int age) { return phones->history(carrier, age); }

bool scan_phone_overloaded(void) { return phones->overloaded((uint32_t)(now_us() / 1000)); }

int scan_tests(scan_test_t *out, int max) {
  const int n = std::min(max, TEST_COUNT);
  for (int i = 0; i < n; i++) {
    const test_state_t &t = tests[i];
    out[i] = {TESTS[i].band, TESTS[i].from, TESTS[i].to, TESTS[i].carrier, i == test_running, t.done, t.db, t.tuned, t.cells, t.id, t.khz};
  }
  return n;
}

// Two checks that do not trust the tuning (console key e). First 1 MHz steps from 1811 to 1830 MHz, both
// ways, with long means at 40 MS/s: where the radio follows, the crystal's line at 1800 or 1840 MHz moves
// across by 1 MHz a step. On the badge (2 January 2027) it follows from 1814 up and
// not at 1811 to 1813; from 1815 to 1825 the line is faint, as it is far from the middle. beside is the same measure 1 MHz to either side of
// where the line should be, to show what noise gives. Then 4G cells in Telstra's 1805-1820, from three
// tunings: one seen at the same frequency and in step from two of them is there, and the radio followed.
void modes_edge() {
  const int FROM = 1811, TO = 1830, PASSES = 4, SPAN = 40, SNAPSHOTS = 40, CELL_ROUNDS = 1500;
  for (int pass = 0; pass < PASSES; pass++) {
    for (int step = 0; step <= TO - FROM; step++) {
      const int mhz = pass % 2 ? TO - step : FROM + step;
      set_progress("edge %d/%d %d MHz", pass + 1, PASSES, mhz);
      if (!listen(mhz, RECEIVER_40_MSPS, SNAPSHOTS, mean)) {
        if (poll_inputs()) return;
        console_logf("EDGE %d pass %d: no capture", mhz, pass + 1);
        continue;
      }
      float db[2], beside[2];
      for (int i = 0; i < 2; i++) {
        const int off = 1800 + 40 * i - mhz;
        const bool seen = abs(off) >= 3 && abs(off) <= 18;
        db[i] = seen ? tunedLine(mean, off, SPAN) : 0;
        beside[i] = seen ? std::max(tunedLine(mean, off - 1, SPAN), tunedLine(mean, off + 1, SPAN)) : 0;
      }
      console_logf("EDGE %d pass %d: 1800 %.2f dB (beside %.2f), 1840 %.2f dB (beside %.2f)", mhz, pass + 1, db[0], beside[0], db[1], beside[1]);
    }
  }

  static const int TUNINGS[] = {1815, 1817, 1819}, LIKELY[] = {1807500, 1810000, 1812400, 1812500, 1812600, 1815000, 1817500};
  struct sight_t { int khz, id, hits; unsigned tunings; int64_t sync; };
  static sight_t sights[32];
  int nsights = 0, tried = 0;
  LteOptions options;
  options.stop = stop_cb;
  options.eager = true;
  for (int round = 0; round < CELL_ROUNDS; round++) {
    const int t = round / 10 % 3, mhz = TUNINGS[t];
    set_progress("edge cells %d/%d", round + 1, CELL_ROUNDS);
    if (!receiver_tune(mhz)) return;
    receiver_prepare();
    int64_t at;
    const uint32_t *smp = grab(RECEIVER_16_MSPS, now_us() + 2000 + round * 833 % 5000, &at);
    if (poll_inputs()) return;
    if (!smp) continue;
    tried++;
    const bool all = round % 30 == 9;         // now and then every centre, 100 kHz apart
    const int count = all ? 101 : (int)(sizeof LIKELY / sizeof LIKELY[0]);
    for (int c = 0; c < count; c++) {
      const int khz = all ? 1807500 + c * 100 : LIKELY[c];
      if (abs(khz - mhz * 1000) > 7000) continue;
      LteCell found[3];
      const int n = lteSearch(smp, khz * 1000.0f - mhz * 1e6f, ppm * 1e-3f * khz, 8000, found, options);
      if (poll_inputs()) return;
      for (int i = 0; i < n; i++) {
        const int64_t sync = at + lroundf(found[i].at);
        int k = 0;
        while (k < nsights && !(sights[k].khz == khz && sights[k].id == found[i].id && in_step(sights[k].sync, sync))) k++;
        if (k == nsights) {
          if (nsights == 32) {                // the one seen least
            k = 0;
            for (int j = 1; j < 32; j++)
              if (sights[j].hits < sights[k].hits) k = j;
          } else nsights++;
          sights[k] = {khz, found[i].id, 0, 0, sync};
        }
        sights[k].hits++;
        sights[k].tunings |= 1u << t;
        sights[k].sync = sync;
        if (sights[k].hits > 1)
          console_logf("EDGECELL %.1f %d snr=%.1f from %d MHz, %d in step, tunings %u%u%u", khz / 1000.0f, found[i].id, found[i].snr, mhz, sights[k].hits,
                       sights[k].tunings & 1, sights[k].tunings >> 1 & 1, sights[k].tunings >> 2 & 1);
      }
    }
    if (round % 100 == 99) console_logf("EDGE cells: %d of %d snapshots searched, %d sights", tried, round + 1, nsights);
  }
  console_logf("EDGE done, %d snapshots searched", tried);
}
