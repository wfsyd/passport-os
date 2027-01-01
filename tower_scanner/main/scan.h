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
} scan_cell_t;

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
