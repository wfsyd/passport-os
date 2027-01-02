// GPL-3.0. The scanner's loop. Strength and cell logic follow tower-compare (lte.cpp, main.cpp,
// activity.h): the noise floor, the 90th percentile per block, and the two-hit rule for cells.
#include "scan.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
extern "C" {
#include "buttons.h"
#include "console.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "receiver.h"
#include "spectrum.h"
#include "towerlog.h"
#include "towerlog_flash.h"
#include "ui.h"
}
#include "busy.h"
#include "network.h"
#include "scan_core.h"
#include <ctime>
#include "lte.h"
#include "places.h"

int city = 1;                                 // PLACES[1] is Syd/Melb, as the app starts there
float ppm = -27.0f;                           // the crystal: about 27 ppm low, as this board is measured
float noise_db;
unsigned gain;
const int64_t LOG_EVERY_US = 300LL * 1000000LL; // a cell or carrier is logged at most this often

namespace {

// 16 MS/s: a snapshot of 16380 samples is 1.02 ms and spans 16 MHz, 512 FFT bins of 31.25 kHz.
const int SNAP_SAMPLES = 16380;
const int LOG_QUEUE = 32;                     // records waiting for a flash write between captures
const uint32_t UNIX_2026 = 1767225600;        // 2026-01-01T00:00:00Z: earlier means the clock was never set
const int64_t DUMP_DEADLINE_US = 60LL * 1000000LL;
const float SPAN_MHZ = 7.5f;                  // half the 16 MHz span, with the ends left out
const float CANDIDATE_MHZ = 5.5f;             // only carriers this close to the tuned frequency
const int PASS_SNAPS = 40;                    // snapshots per centre, spread over the 5 ms sync period
const int64_t STRENGTH_EVERY_US = 30LL * 1000000LL;   // strength sweeps, between centres
const int64_t CLOSE_US = 10LL * 1000000LL;     // two hits this close confirm a cell; otherwise three
const int64_t PENDING_US = 240LL * 1000000LL;  // a cell not confirmed is dropped after about 3 rounds
const float SYNC_US = 5000, SYNC_SLACK_US = 6;        // every cell sends its sync pair every 5 ms
const int64_t IDLE_US = 3600LL * 1000000LL;   // back to passport-os after 60 minutes with no key
const int64_t EXPIRE_US = 900LL * 1000000LL;  // a cell not heard for 15 minutes is dropped
const int MAX_CENTRES = 64;
const int MAX_BLOCKS = SCAN_MAX_BLOCKS;
const int MAX_PPM = 16;

struct centre_t { uint32_t khz; int carrier; };

centre_t centres[MAX_CENTRES];
int ncentres;
uint8_t *codes;                               // BUSY_COLUMNS x BUSY_CELLS, see busy.h
uint32_t power[SPECTRUM_BINS];
bool block_known[MAX_BLOCKS];
float block_db[MAX_BLOCKS];                   // dB above noise, the last survey of each block
int block_busy[MAX_BLOCKS];                   // percent, the last survey of each block; -1 unknown
int64_t strength_logged_us = -1;
towerlog_t tlog;
bool tlog_ok;
towerlog_rec_t logq[LOG_QUEUE];
int logq_n;
bool dump_request, city_request, edge_request;
int page_request = -1;                        // from the PC, shown as if UP had been pressed
const int MAX_CELLS = 48;                     // confirmed and not; the screen shows SCAN_MAX_CELLS
cell_t cells[MAX_CELLS];
int ncells;
float ppm_hist[MAX_PPM];
int nppm;
unsigned round_no;
int rounds_quiet;
bool confirmed_round;
int cursor;
bool need_strength;
int64_t swept_us;
volatile button_t pending = BUTTON_NONE;
int64_t last_input_us;
char progress[48] = "starting";

}  // namespace

int64_t now_us() { return esp_timer_get_time(); }

namespace {

// Busy wait, for showing a message before the restart.
void wait_ms(unsigned ms) {
  int64_t until = now_us() + (int64_t)ms * 1000;
  while (now_us() < until) {}
}

const char *carrier_name(int c) { return CARRIER_NAMES[c]; }

}  // namespace

// Keys: the three buttons, or the console letters u, d and o (a PC at the USB port). Only the PC has
// these: 1 to 8 go to that page, l prints the log, c moves to the next city's licence list, e tests
// the lowest frequencies the radio may tune to.
bool poll_inputs() {
  if (pending != BUTTON_NONE) return true;
  static int64_t yielded;
  if (now_us() - yielded > 200000) {          // yield, so the idle task (and its watchdog) runs
    vTaskDelay(1);
    yielded = now_us();
  }
  button_t b = buttons_poll();
  if (b != BUTTON_NONE) console_logf("KEY %d pressed, %d mV", (int)b, buttons_read_mv());
  if (b == BUTTON_NONE) {
    int c = console_getc();
    if (c == 'u' || c == 'U') b = BUTTON_UP;
    else if (c == 'd' || c == 'D') b = BUTTON_DOWN;
    else if (c == 'o' || c == 'O') b = BUTTON_OK;
    else if (c == 'l' || c == 'L') dump_request = true;      // run by scan_run, between captures
    else if (c == 'c' || c == 'C') city_request = true;
    else if (c == 'e' || c == 'E') edge_request = true;
    else if (c >= '1' && c < '1' + PAGE_COUNT) {
      page_request = c - '1';
      b = BUTTON_UP;
    }
  }
  if (b != BUTTON_NONE) {
    pending = b;
    last_input_us = now_us();
  }
  return pending != BUTTON_NONE;
}

bool stop_cb(void *) { return poll_inputs(); }

namespace {

int carrier_of(uint32_t khz) {
  const Place &p = PLACES[city];
  for (int i = 0; i < p.count; i++)
    if (khz >= (uint32_t)p.blocks[i].from * 1000 && khz <= (uint32_t)p.blocks[i].to * 1000) return p.blocks[i].carrier;
  int best = 0;
  uint32_t bestDiff = ~0u;
  for (int i = 0; i < p.count; i++) {
    uint32_t mid = (uint32_t)(p.blocks[i].from + p.blocks[i].to) * 500;
    uint32_t d = khz > mid ? khz - mid : mid - khz;
    if (d < bestDiff) bestDiff = d, best = p.blocks[i].carrier;
  }
  return best;
}

void add_centre(uint32_t khz) {
  for (int i = 0; i < ncentres; i++)
    if (centres[i].khz == khz) return;
  if (ncentres < MAX_CENTRES) centres[ncentres++] = {khz, carrier_of(khz)};
}

// The centres to visit for the city: the middle of each licensed block, and the LTE carrier's
// centre where it is known. Sydney also has 1835.3 and 1845.3 MHz.
void build_centres() {
  ncentres = 0;
  const Place &p = PLACES[city];
  for (int i = 0; i < p.count; i++) {
    const Block &b = p.blocks[i];
    add_centre((uint32_t)(b.from + b.to) * 500);
    if (b.khz) add_centre((uint32_t)b.khz);
  }
  if (!strcmp(p.name, "Syd/Melb")) {
    add_centre(1835300);
    add_centre(1845300);
  }
  std::sort(centres, centres + ncentres, [](const centre_t &a, const centre_t &b) { return a.khz < b.khz; });
}

}  // namespace

void set_progress(const char *fmt, ...) {
  va_list args;
  va_start(args, fmt);
  vsnprintf(progress, sizeof progress, fmt, args);
  va_end(args);
}

namespace {

uint32_t clock_unix() {
  // The clock is never set here. It is whatever the ESP-IDF RTC boot-time registers give.
  time_t now = time(nullptr);
  return now >= (time_t)UNIX_2026 ? (uint32_t)now : 0;
}

uint32_t uptime_s() { return (uint32_t)(now_us() / 1000000); }

void busy_text(char *out, size_t size, int busy) {
  if (busy < 0) snprintf(out, size, "na");
  else snprintf(out, size, "%d", busy);
}

// The city's block holding khz, or -1.
int block_of(uint32_t khz) {
  const Place &p = PLACES[city];
  for (int i = 0; i < p.count; i++)
    if (khz >= (uint32_t)p.blocks[i].from * 1000 && khz <= (uint32_t)p.blocks[i].to * 1000) return i;
  return -1;
}

int busy_of_khz(uint32_t khz) {
  int b = block_of(khz);
  return b < 0 || b >= MAX_BLOCKS ? -1 : block_busy[b];
}

}  // namespace

towerlog_rec_t make_rec(uint8_t type, int carrier, uint32_t khz, uint16_t id, float snr, float level, int busy,
                        uint16_t hits) {
  towerlog_rec_t r = {};
  r.type = type;
  r.city = (uint8_t)city;
  r.unix_s = clock_unix();
  r.uptime_s = uptime_s();
  r.khz = khz;
  r.cell_id = id;
  r.snr_x10 = std::isnan(snr) ? TOWERLOG_NO_SNR : (int16_t)std::clamp(lroundf(snr * 10), -32000L, 32000L);
  r.level_x10 = (int16_t)std::clamp(lroundf(level * 10), -32000L, 32000L);
  r.carrier = (uint8_t)carrier;
  r.busy = busy < 0 ? TOWERLOG_NO_BUSY : (uint8_t)std::min(busy, 100);
  r.hits = hits;
  return r;
}

// Records are queued during a capture and written only by log_flush, between captures.
void log_push(const towerlog_rec_t &r) {
  if (!tlog_ok) return;
  if (logq_n < LOG_QUEUE) logq[logq_n++] = r;
  else console_logf("LOG queue full, record dropped");
}

void log_flush() {
  for (int i = 0; i < logq_n && tlog_ok; i++) {
    towerlog_rec_t r = logq[i];
    if (towerlog_append(&tlog, &r) != 0) {
      tlog_ok = false;
      console_logf("LOG write failed, logging stopped");
    }
  }
  logq_n = 0;
}

namespace {

// Prints every saved record as CSV between LOGBEGIN and LOGEND. Each line waits for the USB
// buffer for at most 200 ms, and the whole dump for DUMP_DEADLINE_US, so it cannot hang.
void dump_log() {
  dump_request = false;
  int64_t deadline = now_us() + DUMP_DEADLINE_US;
  char line[160];
  auto out = [&](const char *text, size_t n) {
    return console_write_wait(text, n, 200) && now_us() < deadline;
  };
  if (!out("LOGBEGIN\n", 9)) return;
  int n = snprintf(line, sizeof line, "seq,type,city,unix,uptime_s,khz,cell_id,snr_x10,level_x10,carrier,busy,hits\n");
  if (!out(line, n)) return;
  int written = 0;
  for (uint32_t slot = 0; tlog_ok && slot < TOWERLOG_SLOTS; slot++) {
    towerlog_rec_t r;
    if (!towerlog_read_slot(&tlog, slot, &r)) continue;
    n = snprintf(line, sizeof line, "%u,%u,%u,%u,%u,%u,%u,%d,%d,%u,%u,%u\n", (unsigned)r.seq, r.type, r.city,
                 (unsigned)r.unix_s, (unsigned)r.uptime_s, (unsigned)r.khz, r.cell_id, r.snr_x10, r.level_x10,
                 r.carrier, r.busy, r.hits);
    if (!out(line, n)) return;
    written++;
  }
  n = snprintf(line, sizeof line, "LOGEND %d records\n", written);
  out(line, n);
}

// One FFT per 512 samples, averaged over 4 FFTs into a cell of each 125 kHz column, for 8
// snapshots: codes hold each cell's power, half dB steps above -110 dBFS.
// Returns false if the block was not measured (button pressed, capture failed, or overloaded).
bool survey(unsigned mhz) {
  if (!receiver_tune(mhz)) return false;
  for (unsigned s = 0; s < BUSY_SNAPS; s++) {
    if (poll_inputs()) return false;
    const uint32_t *smp = receiver_capture(SNAP_SAMPLES);
    if (!smp) return false;
    int clipped = 0;
    for (int i = 0; i < SNAP_SAMPLES; i++) {
      int v = std::max(abs(receiver_i(smp[i])), abs(receiver_q(smp[i])));
      clipped += v >= 510;
    }
    if (clipped > SNAP_SAMPLES / 1000 && gain >= 4) {
      gain -= 4;
      receiver_gain_manual(gain);
      console_logf("OVERLOAD gain down to %u", gain);
      return false;
    }
    busy_add_snapshot(smp, s, codes, power);
  }
  return true;
}

}  // namespace

const uint32_t *grab(receiver_rate_t rate, int64_t when, int64_t *at) {
  const uint32_t *smp = receiver_capture_at(SNAP_SAMPLES, rate, when, at);
  if (!smp) return nullptr;
  int clipped = 0;
  for (int i = 0; i < SNAP_SAMPLES; i++) clipped += std::max(abs(receiver_i(smp[i])), abs(receiver_q(smp[i]))) >= 510;
  if (clipped <= SNAP_SAMPLES / 1000 || gain < 4) return smp;
  gain -= 4;
  receiver_gain_manual(gain);
  console_logf("OVERLOAD gain down to %u", gain);
  return nullptr;
}

float block_level(int block) { return block < MAX_BLOCKS && block_known[block] ? block_db[block] : -100; }

namespace {

bool measure_noise() {
  float least = 0;
  for (unsigned mhz : {2230u, 2265u, 2720u}) {          // quiet frequencies: no carrier uses them
    if (!survey(mhz)) return false;
    least = std::min(least, busy_level(codes, -SPAN_MHZ, SPAN_MHZ, 0.5f));
  }
  noise_db = least;
  console_logf("NOISE %.1f dBFS", noise_db);
  return true;
}

}  // namespace

bool strength_sweep() {
  set_progress("strength: noise");
  if (!measure_noise()) return false;
  swept_us = now_us();
  const Place &p = PLACES[city];
  // Every block is logged, at most every LOG_EVERY_US: 12 blocks fill the ring in about 12 hours.
  bool log = strength_logged_us < 0 || now_us() - strength_logged_us >= LOG_EVERY_US;
  for (int i = 0; i < p.count && i < MAX_BLOCKS; i++) {
    const Block &b = p.blocks[i];
    const unsigned middle = (unsigned)lroundf((b.from + b.to) / 2.0f), mhz = tunable(middle);
    set_progress("level %d/%d %u MHz", i + 1, p.count, mhz);
    if (!survey(mhz)) return false;
    float from = std::max(b.from + 0.6f - (float)mhz, -SPAN_MHZ);
    float to = std::min(b.to - 0.6f - (float)mhz, SPAN_MHZ);
    if (from >= to) continue;
    busy_result_t r = busy_block(codes, from, to, noise_db);
    block_busy[i] = r.busy < 0 ? -1 : (int)lroundf(r.busy * 100);
    block_db[i] = busy_level(codes, from, to, 0.9f) - noise_db;
    block_known[i] = true;
    if (!log) continue;
    char bt[16];
    busy_text(bt, sizeof bt, block_busy[i]);
    console_logf("STRENGTH %s %.1f dB %u busy=%s", carrier_name(b.carrier), block_db[i], middle, bt);
    log_push(make_rec(TOWERLOG_TYPE_STRENGTH, b.carrier, middle * 1000, TOWERLOG_NO_ID, NAN, block_db[i], block_busy[i], 0));
  }
  if (log) strength_logged_us = now_us();
  return true;
}

namespace {

unsigned within_hz() {
  // Two full rounds with nothing confirmed: search widely on alternate rounds.
  return rounds_quiet >= 2 && (round_no % 2) == 1 ? 45000u : 8000u;
}

float median_ppm() {
  float sorted[MAX_PPM];
  std::copy(ppm_hist, ppm_hist + nppm, sorted);
  std::sort(sorted, sorted + nppm);
  return sorted[nppm / 2];
}

void remove_cell(int i) {
  cells[i] = cells[--ncells];
}

// A cell heard 16 MHz away with the same ID is an alias when the receiver is tuned near it.
// The weaker of the two is dropped. Returns false if the new hit is the weaker one.
bool alias_wins(uint32_t khz, int id, float peak) {
  for (int i = 0; i < ncells;) {
    int64_t d = llabs((int64_t)cells[i].khz - (int64_t)khz);
    if (cells[i].id == id && d >= 15500 && d <= 16500) {   // 16 MHz apart, within 0.5 MHz
      if (cells[i].peak >= peak) return false;
      remove_cell(i);
      continue;
    }
    i++;
  }
  return true;
}

void log_cell(cell_t &e, int64_t when) {
  char bt[16];
  busy_text(bt, sizeof bt, busy_of_khz(e.khz));
  console_logf("CELL %s %.1f %d snr=%.1f hits=%d busy=%s", carrier_name(e.carrier), e.khz / 1000.0f, e.id, e.snr,
               e.hits, bt);
  log_push(make_rec(TOWERLOG_TYPE_CELL, e.carrier, e.khz, (uint16_t)e.id, e.snr, e.peak, busy_of_khz(e.khz), e.hits));
  e.logged_us = when;
}

}  // namespace

// Whether two sync pairs are a whole number of 5 ms periods apart, as one cell's always are. The
// crystal also runs the clock, so its error is taken out; what is left of it widens the limit.
bool in_step(int64_t a_us, int64_t b_us) {
  double apart = (double)(b_us - a_us), period = SYNC_US * (1 - (double)ppm * 1e-6);
  double off = fabs(apart - period * round(apart / period));
  return off <= SYNC_SLACK_US + fabs(apart) * (nppm ? 3e-6 : 40e-6);
}

namespace {

void record(const centre_t &c, const LteCell &f, int64_t when) {
  const int64_t sync = when + (int64_t)lroundf(f.at);
  int hit = -1;
  for (int i = 0; i < ncells; i++)
    if (cells[i].khz == c.khz && cells[i].id == f.id) hit = i;
  if (hit >= 0 && !in_step(cells[hit].sync_us, sync)) {
    // One of the two is false. A confirmed cell stands; a single hit gives way to the newer one.
    if (cells[hit].confirmed) return;
    remove_cell(hit);
    hit = -1;
  }
  if (!alias_wins(c.khz, f.id, f.dbfs)) return;
  hit = -1;                                   // alias_wins may have moved the cells
  for (int i = 0; i < ncells; i++)
    if (cells[i].khz == c.khz && cells[i].id == f.id) hit = i;
  if (hit < 0) {
    if (ncells == MAX_CELLS) {
      // Evict a pending cell first, then the one not heard for longest.
      int victim = 0;
      for (int i = 1; i < ncells; i++) {
        bool pendI = !cells[i].confirmed, pendV = !cells[victim].confirmed;
        if (pendI != pendV ? pendI : cells[i].last_us < cells[victim].last_us) victim = i;
      }
      remove_cell(victim);
    }
    hit = ncells++;
    cells[hit] = {};
    cells[hit].carrier = c.carrier;
    cells[hit].khz = c.khz;
    cells[hit].id = f.id;
    cells[hit].peak = f.dbfs;
    cells[hit].last_us = when;
  }
  cell_t &e = cells[hit];
  // The limit on the timing grows with the gap, so hits far apart say less: then it takes three.
  const bool close = e.hits > 0 && when - e.last_us <= CLOSE_US;
  e.hits++;
  e.snr = f.snr;
  e.peak = std::max(e.peak, f.dbfs);
  e.last_us = when;
  e.sync_us = sync;
  e.offset_hz = f.offsetHz;
  e.frame_us = sync + (f.second ? 5000 : 0);
  if (!e.confirmed && (close || e.hits >= 3)) {
    e.confirmed = true;
    confirmed_round = true;
    log_cell(e, when);
  }
  if (e.confirmed) {
    // Learn the crystal from confirmed cells: the residual offset over the carrier frequency.
    float sample = f.offsetHz / (c.khz * 1000.0f) * 1e6f;
    if (nppm == MAX_PPM) {
      std::copy(ppm_hist + 1, ppm_hist + MAX_PPM, ppm_hist);
      nppm--;
    }
    ppm_hist[nppm++] = sample;
    ppm = median_ppm();
  }
}

void expire(int64_t when) {
  for (int i = 0; i < ncells;)
    if (when - cells[i].last_us > (cells[i].confirmed ? EXPIRE_US : PENDING_US)) remove_cell(i);
    else i++;
}

}  // namespace

// Towers keep time far better than we do: our clock is off by the same share as the crystal.
double our_time(double us) { return us * (1 - (double)ppm * 1e-6); }

int64_t coming_time(int64_t once, int period) {
  const double apart = our_time(period);
  const int64_t now = now_us(), when = once + (int64_t)(ceil((double)(now + 3000 - once) / apart) * apart);
  if (when - now > 18000) vTaskDelay(pdMS_TO_TICKS((when - now - 15000) / 1000));   // the capture waits up to 20 ms
  return when;
}

namespace {

const int AIM_US = 300;                       // how far into an aimed snapshot the PSS should fall
const int AIMED = 8, WIDTH_TRIES = 64, NET_TRIES = 24;

bool width_known(const cell_t &c) { return c.info.mhz > 0; }
bool net_readable(const cell_t &c) { return c.info.mhz >= 3 && !c.net_count && c.net_tries < NET_TRIES; }

bool reachable(const cell_t &c, unsigned mhz, bool moves) {
  return c.confirmed && llabs((int64_t)c.khz - (int64_t)mhz * 1000) <= (int64_t)(CANDIDATE_MHZ * 1000) &&
         now_us() - c.last_us < (moves ? 5 : 60) * 1000000LL;
}

// A cell found again in an aimed snapshot. Its broadcast has a check of its own, so once read it is sure.
void found_again(cell_t &c, const LteCell &f, int64_t at) {
  c.last_us = at;
  c.offset_hz = f.offsetHz;
  c.sync_us = at + lroundf(f.at);
  c.frame_us = c.sync_us + (f.second ? 5000 : 0);
  if (f.info.mhz <= 0) return;
  c.info = f.info;
  c.read_us = c.frame_us;
}

int carrier_named(const cell_t &c) {
  if (c.net[0].country != 505) return -1;
  return c.net[0].network == 1 ? TELSTRA : c.net[0].network == 2 ? OPTUS : c.net[0].network == 3 ? VODAFONE : -1;
}

// One try at the network: it is in the second half of every other frame.
void read_network(cell_t &c, bool moves) {
  const int nudge[3] = {0, 1, -1};            // a 20 MHz cell is wider than a snapshot, so try its edges in turn
  const unsigned near = (c.khz + 500) / 1000;
  const unsigned mhz = c.info.mhz > 15 ? near + nudge[c.net_tries % 3] : c.info.mhz > 10 ? near : c.khz / 1000 + 1;
  c.net_tries++;
  receiver_tune(mhz);
  receiver_prepare();
  const bool odd = (c.info.frame + llround((double)(c.frame_us - c.read_us) / our_time(10000))) & 1;
  int64_t at;
  const uint32_t *smp = grab(RECEIVER_16_MSPS, coming_time(c.frame_us + (odd ? 15000 : 5000) - NETWORK_AT, 20000), &at);
  if (!smp) return;
  LteCell found[3];
  LteOptions options;
  options.stop = stop_cb;
  options.eager = true;
  const float offset = c.khz * 1000.0f - mhz * 1e6f;
  const int n = lteSearch(smp, offset, moves ? c.offset_hz : ppm * 1e-3f * c.khz, 3900, found, options);
  for (int j = 0; j < n; j++) {
    if (found[j].id != c.id || !found[j].second) continue;
    LteCell f = found[j];
    f.info = {};
    found_again(c, f, at);
    f.info = c.info;
    f.info.frame = (c.info.frame + (int)llround((double)(c.frame_us - c.read_us) / our_time(10000)) - 1) & 1023;
    NetworkInfo net = {};
    const int64_t t0 = now_us();
    const NetworkResult result = networkRead((uint32_t *)smp, offset, f, &net);
    const int took = (int)((now_us() - t0) / 1000);
    if (result != NETWORK_READ) {
      console_logf("NET %.1f %d %s try %d, %d ms, PSS at %.0f us", c.khz / 1000.0f, c.id, result == NETWORK_HALF ? "half read" : "nothing",
                   c.net_tries, took, f.at);
      return;
    }
    c.net_count = net.count;
    for (int i = 0; i < 2 && i < net.count; i++)
      c.net[i] = {(int16_t)net.code[i].country, (int16_t)net.code[i].network, (int16_t)net.code[i].digits};
    c.area = net.area;
    c.number = net.cell;
    if (carrier_named(c) >= 0) c.carrier = carrier_named(c);
    console_logf("NET %.1f %d is %d-%0*d, %d sharing, area %d, tower %u sector %u, try %d, %d ms", c.khz / 1000.0f, c.id, net.code[0].country,
                 net.code[0].digits, net.code[0].network, net.count, net.area, (unsigned)(net.cell >> 8), (unsigned)(net.cell & 255),
                 c.net_tries, took);
    towerlog_rec_t r = make_rec(TOWERLOG_TYPE_NETWORK, c.carrier, c.khz, (uint16_t)c.id, 0, 0,
                                net.code[0].country == 505 ? net.code[0].network : -1, (uint16_t)net.area);
    r.snr_x10 = (int16_t)(net.cell & 0xFFFF);
    r.level_x10 = (int16_t)(net.cell >> 16);
    log_push(r);
    return;
  }
}

}  // namespace

bool still_trying(const cell_t &c) {
  return c.net_count ? false : width_known(c) ? net_readable(c) : c.width_tries < WIDTH_TRIES;
}

bool aim_cells(cell_t *list, int n, unsigned mhz, bool moves) {
  for (int s = 0; s < AIMED; s++) {
    if (poll_inputs()) return false;
    cell_t *next = nullptr;                   // whichever unread one has had the fewest tries
    for (int i = 0; i < n; i++)
      if (!width_known(list[i]) && list[i].width_tries < WIDTH_TRIES && reachable(list[i], mhz, moves) &&
          (!next || list[i].width_tries < next->width_tries))
        next = &list[i];
    if (!next) break;
    cell_t &c = *next;
    c.width_tries++;
    receiver_tune(mhz);
    receiver_prepare();
    int64_t at;
    const uint32_t *smp = grab(RECEIVER_16_MSPS, coming_time(c.frame_us - AIM_US, 10000), &at);
    if (!smp) continue;
    LteCell found[3];
    LteOptions options;
    options.stop = stop_cb;
    options.eager = true;
    options.broadcast = c.id;
    const int k = lteSearch(smp, c.khz * 1000.0f - mhz * 1e6f, moves ? c.offset_hz : ppm * 1e-3f * c.khz, 3900, found, options);
    for (int j = 0; j < k; j++) {
      if (found[j].id != c.id) continue;
      if (!moves && !in_step(c.sync_us, at + lroundf(found[j].at))) continue;
      found_again(c, found[j], at);
      if (!width_known(c)) continue;
      console_logf("WIDTH %.1f %d is %.1f MHz, %d antennas, frame %d, try %d", c.khz / 1000.0f, c.id, c.info.mhz, c.info.ports, c.info.frame,
                   c.width_tries);
      log_push(make_rec(TOWERLOG_TYPE_WIDTH, c.carrier, c.khz, (uint16_t)c.id, found[j].snr, c.info.mhz, -1, (uint16_t)c.info.ports));
    }
  }
  return !poll_inputs();
}

bool read_networks(cell_t *list, int n, unsigned mhz, bool moves) {
  for (int i = 0; i < n; i++)
    for (int t = 0; t < 3 && net_readable(list[i]) && reachable(list[i], mhz, moves); t++) {
      if (poll_inputs()) return false;
      read_network(list[i], moves);
    }
  return !poll_inputs();
}

namespace {

// Snapshots at phases spread over the 5 ms sync period, then each candidate carrier within
// 5.5 MHz of the tuned frequency. Returns false if a button was pressed.
bool cell_pass(const centre_t &c) {
  unsigned T = tunable((c.khz + 500) / 1000);
  if (!receiver_tune(T)) return false;
  int cand[MAX_CENTRES], ncand = 0;
  for (int j = 0; j < ncentres; j++) {
    int64_t d = llabs((int64_t)centres[j].khz - (int64_t)T * 1000);
    if (d <= (int64_t)(CANDIDATE_MHZ * 1000)) cand[ncand++] = j;
  }
  unsigned within = within_hz();
  LteOptions options;
  options.stop = stop_cb;
  options.eager = true;
  int64_t findUs = 0;
  receiver_prepare();
  for (int s = 0; s < PASS_SNAPS; s++) {
    if (poll_inputs()) return false;
    int64_t target = now_us() + 1500;       // filling the buffer comes first
    int64_t phase = (int64_t)s * 5000 / PASS_SNAPS;
    int64_t when = target - target % 5000 + phase;
    if (when < target) when += 5000;
    int64_t at = 0;
    const uint32_t *smp = receiver_capture_at(SNAP_SAMPLES, RECEIVER_16_MSPS, when, &at);
    if (!smp) continue;
    for (int k = 0; k < ncand; k++) {
      const centre_t &cc = centres[cand[k]];
      LteCell found[3];
      float offsetHz = ((float)cc.khz - (float)T * 1000.0f) * 1000.0f;
      float errorHz = ppm * 1e-6f * cc.khz * 1000.0f;
      int64_t t0 = now_us();
      int n = lteSearch(smp, offsetHz, errorHz, (float)within, found, options);
      findUs += now_us() - t0;
      for (int i = 0; i < n; i++) record(cc, found[i], at);
      if (pending != BUTTON_NONE) return false;
    }
  }
  console_logf("TIMING find=%lld ms", (long long)(findUs / 1000));
  return aim_cells(cells, ncells, T, false) && read_networks(cells, ncells, T, false);
}

void end_round() {
  round_no++;
  if (confirmed_round) rounds_quiet = 0;
  else rounds_quiet++;
  confirmed_round = false;
  int64_t now = now_us();
  expire(now);
  for (int i = 0; i < ncells; i++)
    if (cells[i].confirmed && now - cells[i].logged_us >= LOG_EVERY_US) log_cell(cells[i], now);
  size_t freeNow = heap_caps_get_free_size(MALLOC_CAP_8BIT);
  size_t freeMin = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
  console_logf("HEAP free=%u min=%u", (unsigned)freeNow, (unsigned)freeMin);
  int sure = 0;
  for (int i = 0; i < ncells; i++) sure += cells[i].confirmed;
  console_logf("ROUND %u crystal %.2f ppm, %d cells, %d unconfirmed, quiet %d", round_no, ppm, sure, ncells - sure,
               rounds_quiet);
}

void reset_city() {
  build_centres();
  ncells = 0;
  round_no = 0;
  rounds_quiet = 0;
  confirmed_round = false;
  cursor = 0;
  need_strength = true;
  strength_logged_us = -1;
  for (int i = 0; i < MAX_BLOCKS; i++) block_busy[i] = -1, block_known[i] = false;
  console_logf("CITY %s, %d centres", PLACES[city].name, ncentres);
}

// Handles one key. OK restarts into passport-os, the only way back to it.
void handle_key(button_t key) {
  switch (key) {
    case BUTTON_UP:
    case BUTTON_DOWN:
      ui_step_page(page_request >= 0 ? page_request - (int)ui_page() : key == BUTTON_UP ? -1 : 1);
      page_request = -1;
      console_logf("PAGE %d", (int)ui_page() + 1);
      ui_redraw();
      break;
    case BUTTON_OK:
      console_logf("OK, restarting into passport-os");
      log_flush();
      ui_message("Returning", "to passport-os");
      wait_ms(300);
      esp_restart();
      break;
    default:
      break;
  }
}

}  // namespace

bool scan_init(void) {
  if (!codes) codes = (uint8_t *)malloc(BUSY_CODES_SIZE);
  if (!codes) return false;
  tlog_ok = towerlog_flash_open(&tlog);
  if (!tlog_ok) console_logf("LOG partition unavailable, saving off");
  else console_logf("LOG %u records saved, %s", (unsigned)tlog.valid, tlog.erased_garbage ? "erased garbage" : "ok");
  last_input_us = now_us();
  gain = receiver_gain_max() * 3 / 4;
  receiver_gain_manual(gain);
  reset_city();
  if (!modes_begin()) return false;
  if (!networkBegin()) console_logf("WARN no memory to read networks");
  console_logf("HEAP free=%u after setup", (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT));
  return true;
}

void scan_run(void) {
  ui_redraw();
  for (;;) {
    poll_inputs();
    if (dump_request) dump_log();
    if (edge_request) {
      edge_request = false;
      modes_edge();
      need_strength = true;
      continue;
    }
    if (city_request) {
      city_request = false;
      city = (city + 1) % PLACE_COUNT;
      reset_city();
      ui_redraw();
    }
    log_flush();
    if (pending != BUTTON_NONE) {
      button_t key = pending;
      pending = BUTTON_NONE;
      handle_key(key);
      continue;
    }
    if (now_us() - last_input_us > IDLE_US) {
      console_logf("IDLE 60 minutes, back to passport-os");
      log_flush();
      esp_restart();
    }
    static scan_page_t shown = PAGE_COMPARE;
    const scan_page_t page = ui_page();
    const bool fresh = page != shown;
    shown = page;
    if (page >= PAGE_NR) {
      // The cells of the other pages go stale meanwhile, and are dropped as usual afterwards.
      if (page == PAGE_NR) modes_nr(fresh);
      else if (page == PAGE_STARLINK) modes_starlink(fresh);
      else if (page == PAGE_PHONES) modes_phones(fresh);
      else modes_test(fresh);
      need_strength = true;
      continue;
    }
    if (need_strength) {
      need_strength = false;
      if (!strength_sweep()) continue;
      ui_redraw();
      continue;
    }
    // One centre at a time; a full pass over them is a round. A key ends it early, and is then
    // handled at the top of the loop.
    if (ncentres > 0) {
      set_progress("cells %d/%d %.1f MHz", cursor + 1, ncentres, centres[cursor].khz / 1000.0f);
      if (!cell_pass(centres[cursor])) continue;
      ui_redraw();
      if (++cursor == ncentres) {
        cursor = 0;
        end_round();
      }
    }
    if (now_us() - swept_us >= STRENGTH_EVERY_US) need_strength = true;
  }
}

const char *scan_city(void) { return PLACES[city].name; }

unsigned scan_saved(void) { return tlog_ok ? tlog.valid : 0; }

int scan_cells(scan_cell_t *out, int max) {
  // Confirmed cells only, lowest frequency first.
  uint8_t sorted[MAX_CELLS];
  int n = 0;
  for (int i = 0; i < ncells; i++)
    if (cells[i].confirmed) sorted[n++] = (uint8_t)i;
  std::sort(sorted, sorted + n, [](int a, int b) {
    return cells[a].khz != cells[b].khz ? cells[a].khz < cells[b].khz : cells[a].id < cells[b].id;
  });
  int64_t now = now_us();
  int count = std::min(n, max);
  for (int i = 0; i < count; i++)
  {
    const cell_t &c = cells[sorted[i]];
    out[i] = {};
    out[i].carrier = c.carrier;
    out[i].mhz = c.khz / 1000.0f;
    out[i].id = c.id;
    out[i].snr = c.snr;
    out[i].hits = c.hits;
    out[i].age_s = (int)((now - c.last_us) / 1000000);
    out[i].width_mhz = c.info.mhz;
    out[i].ports = c.info.mhz > 0 ? c.info.ports : 0;
    out[i].net_count = c.net_count;
    for (int k = 0; k < 2; k++) out[i].net[k] = {c.net[k].country, c.net[k].network, c.net[k].digits};
    out[i].area = c.area;
    out[i].tower = c.number >> 8;
    out[i].sector = c.number & 255;
    out[i].trying = still_trying(c);
  }
  return count;
}

int scan_blocks(scan_block_t *out, int max) {
  const Place &p = PLACES[city];
  int count = std::min({p.count, max, MAX_BLOCKS});
  for (int i = 0; i < count; i++) {
    const Block &b = p.blocks[i];
    out[i] = {b.carrier, b.band, b.from, b.to, block_known[i], block_db[i], block_busy[i], 0};
  }
  for (int c = 0; c < ncells; c++) {
    int i = cells[c].confirmed ? block_of(cells[c].khz) : -1;
    if (i >= 0 && i < count) out[i].cells++;
  }
  return count;
}

void scan_progress(char *out, int size) {
  snprintf(out, size, "%s", progress);
}
