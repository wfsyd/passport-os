// The scanner's state and loop: carrier strength sweeps, LTE cell passes, and the screen's view.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define SCAN_CARRIERS 3
#define SCAN_MAX_CELLS 24

#define SCAN_MAX_BLOCKS 16
#define SCAN_MAX_NR 16
#define SCAN_MAX_PASSES 12
#define SCAN_MAX_TESTS 17
#define SCAN_HISTORY 112     // points in the Starlink and phone graphs

// The pages, in the order UP and DOWN step through them. The first four share one scan; each of the
// others listens in its own way while it is shown.
typedef enum {
  PAGE_COMPARE,        // one summary per carrier
  PAGE_FREQUENCIES,    // every licensed block
  PAGE_CELLS,          // 4G cells
  PAGE_NETWORKS,       // whose each 4G cell is, as read from the cell itself
  PAGE_NR,             // 5G cells
  PAGE_STARLINK,       // Starlink's phone service
  PAGE_PHONES,         // phones sending nearby
  PAGE_TEST,           // can the radio really tune here? every band the carriers use
  PAGE_COUNT
} scan_page_t;

// One licensed block of frequencies: who holds it, and how strong it is here.
typedef struct {
  int carrier;         // 0 Telstra, 1 Optus, 2 Vodafone
  int band;
  int from, to;        // MHz
  bool known;          // measured at least once
  float db;            // dB above the noise floor
  int busy_pct;        // 0 to 100; -1 if too weak to tell
  int cells;           // confirmed cells heard in the block
} scan_block_t;

typedef struct {
  int carrier;         // 0 Telstra, 1 Optus, 2 Vodafone
  float mhz;
  int id;
  float snr;
  int hits;
  int age_s;
  float width_mhz;     // channel width; 0 until the cell's broadcast is read
  int ports;           // its antennas: 1, 2 or 4; 0 until read
  // The network, read from the cell: 505-01 is country 505, network 1, 2 digits.
  int net_count;       // networks sharing the cell; 0 until read
  struct { int country, network, digits; } net[2];   // the first two
  int area;            // tracking area code
  uint32_t tower;      // tower number
  int sector;
  bool trying;         // still trying to read the network; false with net_count 0: too weak
} scan_cell_t;

typedef struct {
  int carrier, band;   // from the licence list: a 5G cell's ID does not say whose it is
  int khz, id;         // where its sync signal is, and its physical cell ID, 0 to 1007
  float snr, db;       // quality, and dB above noise
  int age_s;
} scan_nr_t;

// One pass of a satellite (or a tower on the same channel).
typedef struct {
  int age_s, lasted_s;
  int khz;
  int id;              // -1: a signal that was not decoded
  float db, shift_khz; // peak dB above noise; how far off frequency it was
  int country, network, digits;   // country 0 until read. Starlink sends 505-11, Telstra's towers 505-01
} scan_pass_t;

typedef struct {
  int level;           // 0 learning, 1 quiet, 2 some, 3 busy
  float busy;          // 0 to 1
  float db;            // the latest burst, above the background
  int mhz;             // where it was; 0 if none yet
  int age_s;
  int at_least;        // phones sending at the same instant lately: 0, 1, 2...
} scan_phone_t;

// One block of the all-frequencies test.
typedef enum { TUNED_UNKNOWN, TUNED_NO, TUNED_LIKELY, TUNED_PROVEN } scan_tuned_t;
typedef struct {
  const char *band;    // "700", "1800"...
  int from, to;        // MHz
  int carrier;         // -1: not known who holds it
  bool running, done;  // being tested now; tested at least once
  float db;            // dB above the noise floor, if done
  scan_tuned_t tuned;  // PROVEN: a repeating cell decoded here. LIKELY: the crystal's own line moved as it
                       // should when retuned. NO: it did not. UNKNOWN: nothing to tell by.
  int cells;           // repeating cells decoded
  int id, khz;         // one of them, if any
} scan_test_t;

int scan_nr(scan_nr_t *out, int max);
int scan_passes(scan_pass_t *out, int max);
// Level of Starlink channel 0 (2622.5 MHz) or 1 (2627.5), dB above noise, age 0 the newest. False if none.
bool scan_star_level(int channel, int age, float *db);
scan_phone_t scan_phone(int carrier);
// 0 to 255 for each pass over the phones' frequencies, age 0 the newest.
int scan_phone_history(int carrier, int age);
bool scan_phone_overloaded(void);   // a phone so close that the others may be ghosts
int scan_tests(scan_test_t *out, int max);

// Run the scanner until a button or the idle timer restarts the device. Does not return.
void scan_run(void);

// The licence list in use, e.g. "Syd/Melb". It only names the carriers; the screen does not show it.
const char *scan_city(void);
// Snapshot for the screen, copied out between captures. Returns the number of cells (confirmed only).
int scan_cells(scan_cell_t *out, int max);
// Every block, lowest frequency first. Returns the number of blocks.
int scan_blocks(scan_block_t *out, int max);
// Records saved in the log partition (the ring's valid records), 0 if it is unavailable.
unsigned scan_saved(void);
// A short progress line, e.g. "strength 3/9" or "cells 2/14, 1845.0 MHz".
void scan_progress(char *out, int size);
// The tables the scanner needs (heap). False if memory is short.
bool scan_init(void);

#ifdef __cplusplus
}
#endif
