// What scan.cpp shares with scan_modes.cpp: the keys, the log, the radio's settings and the work on one
// LTE cell. GPL-3.0.
#pragma once
#include <cstdint>
extern "C" {
#include "receiver.h"
#include "towerlog.h"
}
#include "lte.h"

// A 4G cell, or on the Starlink page a satellite's.
struct cell_t {
  int carrier;
  uint32_t khz;
  int id;
  float snr, peak;
  int hits;
  bool confirmed;
  int64_t last_us, logged_us, sync_us;
  float offset_hz;          // from where it should be, by our crystal
  int64_t frame_us;         // when one of its 10 ms frames began (its PSS)
  LteInfo info;             // from its broadcast; info.mhz is 0 until then
  int64_t read_us;          // when the frame that info.frame numbers began
  int width_tries, net_tries;
  int net_count;            // networks sharing it; 0 until read
  struct { int16_t country, network, digits; } net[2];
  int area;
  uint32_t number;          // 28 bits: the tower, then 8 bits of sector
};

extern int city;            // in PLACES
extern float ppm;           // the crystal's error
extern float noise_db;      // dBFS in one 31.25 kHz bin at 16 MS/s, on a quiet frequency
extern unsigned gain;
extern const int64_t LOG_EVERY_US;

int64_t now_us();
bool poll_inputs();         // true once a key waits
bool stop_cb(void *);       // the same, for the finders
void set_progress(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
towerlog_rec_t make_rec(uint8_t type, int carrier, uint32_t khz, uint16_t id, float snr, float level, int busy, uint16_t hits);
void log_push(const towerlog_rec_t &r);
void log_flush();
// Blocks of the licence list: how many, and dB above noise at the last sweep (-100: not measured).
float block_level(int block);
bool strength_sweep();      // measures every block; false if a key stopped it

// Where to tune for something at mhz. On the badge the radio follows from 1814 MHz up and not at 1813, so the
// middle of 1805-1820 is heard from 1815, off to one side.
inline unsigned tunable(unsigned mhz) { return mhz >= 1804 && mhz < 1815 ? 1815 : mhz; }

// A full snapshot; turns the gain down, and returns null, if it is overloaded.
const uint32_t *grab(receiver_rate_t rate, int64_t when, int64_t *at);
double our_time(double us);                                    // a tower's microseconds on our clock
int64_t coming_time(int64_t once, int period);                 // when something that comes every period is next due
bool in_step(int64_t a_us, int64_t b_us);                      // two sync signals a whole number of 5 ms apart

// Aims snapshots at the cells that the tuned frequency reaches and whose width is not known yet, and then
// reads which network they belong to. moves: satellites, which shift in frequency. False if a key waits.
bool aim_cells(cell_t *list, int n, unsigned mhz, bool moves);
bool read_networks(cell_t *list, int n, unsigned mhz, bool moves);
bool still_trying(const cell_t &c);

// The pages that listen in their own way. Each does one short piece of work, so that the caller can see to
// the keys and the log; fresh is true the first time after another page was shown.
bool modes_begin();
void modes_nr(bool fresh);
void modes_starlink(bool fresh);
void modes_phones(bool fresh);
void modes_test(bool fresh);
void modes_edge();           // console key e: does the radio tune to 1811-1830 MHz?
