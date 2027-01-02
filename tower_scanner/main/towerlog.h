// Saved log: a ring of 32-byte records in the towerlog partition. GPL-3.0.
// The ring logic here is pure C (host-testable); towerlog_flash.c is the only part that calls
// esp_partition, and it only ever touches the towerlog partition.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define TOWERLOG_REC_SIZE 32u
#define TOWERLOG_SECTOR 4096u
#define TOWERLOG_SECTORS 14u
#define TOWERLOG_PER_SECTOR (TOWERLOG_SECTOR / TOWERLOG_REC_SIZE)
#define TOWERLOG_SLOTS (TOWERLOG_PER_SECTOR * TOWERLOG_SECTORS)
#define TOWERLOG_MAGIC 0x54
#define TOWERLOG_VERSION 1
#define TOWERLOG_TYPE_CELL 1
#define TOWERLOG_TYPE_STRENGTH 2
// These reuse the fields, as tools/tower_log.py decodes them:
#define TOWERLOG_TYPE_NETWORK 3    // busy: 505-xx; hits: area; level_x10, snr_x10: the cell number's halves
#define TOWERLOG_TYPE_WIDTH 4      // level_x10: channel width; hits: antennas
#define TOWERLOG_TYPE_NR 5         // a 5G cell, as type 1
#define TOWERLOG_TYPE_SKY 6        // a cell on Starlink's channels; snr_x10: shift in units of 10 Hz; busy: 505-xx
#define TOWERLOG_TYPE_PHONES 7     // busy: share of time; level_x10: latest burst; hits: phones at once
#define TOWERLOG_TYPE_TEST 8       // busy: scan_tuned_t, 255 about to try; hits: repeating cells
#define TOWERLOG_TYPE_TEST_CELL 9  // a repeating cell in the test, as type 1
#define TOWERLOG_NO_ID 0xFFFF
#define TOWERLOG_NO_SNR 0x7FFF
#define TOWERLOG_NO_BUSY 255

typedef struct {
  uint8_t type, city;
  uint32_t seq;        // set by towerlog_append
  uint32_t unix_s;     // 0 if the clock was not set
  uint32_t uptime_s;
  uint32_t khz;
  uint16_t cell_id;
  int16_t snr_x10;     // TOWERLOG_NO_SNR if none
  int16_t level_x10;   // cell: dBFS peak; strength: dB above the noise floor
  uint8_t carrier, busy;
  uint16_t hits;
} towerlog_rec_t;

// The partition, as the ring sees it. write only ever targets erased bytes.
typedef struct {
  void *ctx;
  uint32_t size;
  int (*read)(void *ctx, uint32_t off, void *buf, uint32_t len);
  int (*write)(void *ctx, uint32_t off, const void *buf, uint32_t len);
  int (*erase)(void *ctx, uint32_t off);      // one sector, at a sector boundary
} towerlog_io_t;

typedef struct {
  towerlog_io_t io;
  uint32_t next_slot;  // 0..TOWERLOG_SLOTS-1
  uint32_t next_seq;   // 1 when empty
  uint32_t valid;      // valid records found at open, plus those appended since
  bool erased_garbage; // open erased a partition holding no valid record
} towerlog_t;

uint16_t towerlog_crc16(const uint8_t *p, size_t n);
// Encodes the record, seq included, into 32 bytes (little-endian, CRC last).
void towerlog_encode(const towerlog_rec_t *r, uint8_t out[TOWERLOG_REC_SIZE]);
// False for a blank, torn or foreign slot.
bool towerlog_decode(const uint8_t in[TOWERLOG_REC_SIZE], towerlog_rec_t *r);
bool towerlog_blank(const uint8_t in[TOWERLOG_REC_SIZE]);

// Scans the ring for the newest valid record. Erases a partition that holds garbage and no valid
// record (once). Returns 0, or a negative value if the partition cannot be read.
int towerlog_open(towerlog_t *l, towerlog_io_t io);
// Appends one record, assigning its seq. Erases a sector when the write enters it. 0 on success.
int towerlog_append(towerlog_t *l, towerlog_rec_t *r);
// Reads the slot; false if it holds no valid record.
bool towerlog_read_slot(const towerlog_t *l, uint32_t slot, towerlog_rec_t *out);

#ifdef __cplusplus
}
#endif
