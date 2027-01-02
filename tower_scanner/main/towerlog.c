// Saved log ring: see towerlog.h. Pure logic, no ESP-IDF headers. GPL-3.0.
#include "towerlog.h"
#include <string.h>

_Static_assert(TOWERLOG_REC_SIZE == 32, "a tower log record is 32 bytes");
_Static_assert(TOWERLOG_SECTOR % TOWERLOG_REC_SIZE == 0, "records fill whole sectors");
_Static_assert(TOWERLOG_SLOTS == 1792, "14 sectors of 128 records");

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) {
  for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t get32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint16_t towerlog_crc16(const uint8_t *p, size_t n) {
  uint16_t crc = 0xFFFF;                               // CRC-16/CCITT-FALSE
  for (size_t i = 0; i < n; i++) {
    crc ^= (uint16_t)p[i] << 8;
    for (int b = 0; b < 8; b++) crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
  }
  return crc;
}

void towerlog_encode(const towerlog_rec_t *r, uint8_t out[TOWERLOG_REC_SIZE]) {
  memset(out, 0, TOWERLOG_REC_SIZE);
  out[0] = TOWERLOG_MAGIC;
  out[1] = TOWERLOG_VERSION;
  out[2] = r->type;
  out[3] = r->city;
  put32(out + 4, r->seq);
  put32(out + 8, r->unix_s);
  put32(out + 12, r->uptime_s);
  put32(out + 16, r->khz);
  put16(out + 20, r->cell_id);
  put16(out + 22, (uint16_t)r->snr_x10);
  put16(out + 24, (uint16_t)r->level_x10);
  out[26] = r->carrier;
  out[27] = r->busy;
  put16(out + 28, r->hits);
  put16(out + 30, towerlog_crc16(out, 30));
}

bool towerlog_blank(const uint8_t in[TOWERLOG_REC_SIZE]) {
  for (unsigned i = 0; i < TOWERLOG_REC_SIZE; i++)
    if (in[i] != 0xFF) return false;
  return true;
}

bool towerlog_decode(const uint8_t in[TOWERLOG_REC_SIZE], towerlog_rec_t *r) {
  if (in[0] != TOWERLOG_MAGIC || in[1] != TOWERLOG_VERSION) return false;
  if (get16(in + 30) != towerlog_crc16(in, 30)) return false;
  r->type = in[2];
  r->city = in[3];
  r->seq = get32(in + 4);
  r->unix_s = get32(in + 8);
  r->uptime_s = get32(in + 12);
  r->khz = get32(in + 16);
  r->cell_id = get16(in + 20);
  r->snr_x10 = (int16_t)get16(in + 22);
  r->level_x10 = (int16_t)get16(in + 24);
  r->carrier = in[26];
  r->busy = in[27];
  r->hits = get16(in + 28);
  return true;
}

static int slot_read(const towerlog_io_t *io, uint32_t slot, uint8_t out[TOWERLOG_REC_SIZE]) {
  return io->read(io->ctx, slot * TOWERLOG_REC_SIZE, out, TOWERLOG_REC_SIZE);
}

bool towerlog_read_slot(const towerlog_t *l, uint32_t slot, towerlog_rec_t *out) {
  uint8_t raw[TOWERLOG_REC_SIZE];
  if (slot >= TOWERLOG_SLOTS || slot_read(&l->io, slot, raw) != 0) return false;
  return towerlog_decode(raw, out);
}

static int erase_all(const towerlog_io_t *io) {
  for (uint32_t s = 0; s < TOWERLOG_SECTORS; s++)
    if (io->erase(io->ctx, s * TOWERLOG_SECTOR) != 0) return -1;
  return 0;
}

int towerlog_open(towerlog_t *l, towerlog_io_t io) {
  memset(l, 0, sizeof *l);
  l->io = io;
  l->next_seq = 1;
  uint32_t newest_slot = 0, newest_seq = 0, valid = 0, other = 0;
  bool found = false;
  uint8_t raw[TOWERLOG_REC_SIZE];
  towerlog_rec_t r;
  for (uint32_t s = 0; s < TOWERLOG_SLOTS; s++) {
    if (slot_read(&io, s, raw) != 0) return -1;
    if (towerlog_blank(raw)) continue;
    if (!towerlog_decode(raw, &r)) {
      other++;                                          // torn write, or garbage
      continue;
    }
    valid++;
    if (!found || r.seq > newest_seq) {
      newest_seq = r.seq;
      newest_slot = s;
      found = true;
    }
  }
  if (!found) {
    if (other) {                                        // a garbage partition: erase it, once
      if (erase_all(&io) != 0) return -1;
      l->erased_garbage = true;
    }
    l->next_slot = 0;
    l->next_seq = 1;
    return 0;
  }
  l->next_slot = (newest_slot + 1) % TOWERLOG_SLOTS;
  l->next_seq = newest_seq + 1;
  l->valid = valid;
  return 0;
}

int towerlog_append(towerlog_t *l, towerlog_rec_t *r) {
  uint8_t raw[TOWERLOG_REC_SIZE];
  for (uint32_t tries = 0; tries < TOWERLOG_SLOTS; tries++) {
    uint32_t slot = l->next_slot;
    // Entering a sector: it holds only the oldest records in the ring, so erase it first.
    if (slot % TOWERLOG_PER_SECTOR == 0 && l->io.erase(l->io.ctx, slot * TOWERLOG_REC_SIZE) != 0) return -1;
    if (slot_read(&l->io, slot, raw) != 0) return -1;
    if (towerlog_blank(raw)) {
      r->seq = l->next_seq;
      towerlog_encode(r, raw);
      if (l->io.write(l->io.ctx, slot * TOWERLOG_REC_SIZE, raw, TOWERLOG_REC_SIZE) != 0) return -1;
      l->next_slot = (slot + 1) % TOWERLOG_SLOTS;
      l->next_seq++;
      l->valid++;
      return 0;
    }
    l->next_slot = (slot + 1) % TOWERLOG_SLOTS;          // a torn slot in the middle of a sector
  }
  return -1;
}
