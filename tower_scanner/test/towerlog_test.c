/* Host test for the saved-log ring (main/towerlog.c). Uses a RAM flash that enforces NOR rules:
 * a write may only change erased (0xFF) bytes, and an erase sets a whole sector to 0xFF. GPL-3.0.
 * Covers: wrap, torn write, blank tolerance, garbage start (erased once), resume, CRC and encoding. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "towerlog.h"

#define FLASH_BYTES (TOWERLOG_SECTOR * TOWERLOG_SECTORS)
static uint8_t flash[FLASH_BYTES];
static int erases;
static int failures;

static int f_read(void *ctx, uint32_t off, void *buf, uint32_t len) {
  (void)ctx;
  if (off + len > FLASH_BYTES) return -1;
  memcpy(buf, flash + off, len);
  return 0;
}
static int f_write(void *ctx, uint32_t off, const void *buf, uint32_t len) {
  (void)ctx;
  if (off + len > FLASH_BYTES) return -1;
  for (uint32_t i = 0; i < len; i++)
    if (flash[off + i] != 0xFF) {
      fprintf(stderr, "write over programmed byte at %u\n", (unsigned)(off + i));
      failures++;
      return -1;
    }
  memcpy(flash + off, buf, len);
  return 0;
}
static int f_erase(void *ctx, uint32_t off) {
  (void)ctx;
  if (off % TOWERLOG_SECTOR || off >= FLASH_BYTES) return -1;
  memset(flash + off, 0xFF, TOWERLOG_SECTOR);
  erases++;
  return 0;
}
static towerlog_io_t io(void) {
  towerlog_io_t i = {NULL, FLASH_BYTES, f_read, f_write, f_erase};
  return i;
}

#define CHECK(cond, ...)                          \
  do {                                            \
    if (!(cond)) {                                \
      fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
      fprintf(stderr, __VA_ARGS__);               \
      fprintf(stderr, "\n");                      \
      failures++;                                 \
    }                                             \
  } while (0)

static towerlog_rec_t sample(uint32_t n) {
  towerlog_rec_t r = {0};
  r.type = (n % 2) ? TOWERLOG_TYPE_CELL : TOWERLOG_TYPE_STRENGTH;
  r.city = (uint8_t)(n % 7);
  r.unix_s = 1800000000u + n;
  r.uptime_s = n * 3;
  r.khz = 1840000u + n;
  r.cell_id = (uint16_t)(n & 0x1FF);
  r.snr_x10 = (int16_t)(n % 200) - 100;
  r.level_x10 = (int16_t)(n % 300) - 150;
  r.carrier = (uint8_t)(n % 3);
  r.busy = (uint8_t)(n % 101);
  r.hits = (uint16_t)(n % 9);
  return r;
}

static void test_encode(void) {
  towerlog_rec_t r = sample(5), d;
  uint8_t raw[TOWERLOG_REC_SIZE];
  r.seq = 77;
  towerlog_encode(&r, raw);
  CHECK(raw[0] == TOWERLOG_MAGIC && raw[1] == TOWERLOG_VERSION, "magic and version");
  CHECK(raw[4] == 77 && raw[5] == 0 && raw[6] == 0 && raw[7] == 0, "seq is little-endian");
  CHECK(towerlog_decode(raw, &d), "decode own encoding");
  CHECK(d.seq == 77 && d.khz == r.khz && d.snr_x10 == r.snr_x10 && d.level_x10 == r.level_x10 && d.busy == r.busy,
        "fields survive encode/decode");
  raw[10] ^= 1;
  CHECK(!towerlog_decode(raw, &d), "a flipped bit fails the CRC");
  CHECK(towerlog_crc16((const uint8_t *)"123456789", 9) == 0x29B1, "CRC-16/CCITT-FALSE check value");
}

static void test_wrap_and_resume(void) {
  memset(flash, 0xFF, sizeof flash);
  erases = 0;
  towerlog_t l;
  CHECK(towerlog_open(&l, io()) == 0 && l.next_seq == 1 && l.next_slot == 0, "blank ring opens at slot 0");
  const uint32_t N = TOWERLOG_SLOTS + 500;           /* past one full wrap */
  for (uint32_t n = 1; n <= N; n++) {
    towerlog_rec_t r = sample(n);
    CHECK(towerlog_append(&l, &r) == 0, "append %u", (unsigned)n);
  }
  CHECK(l.next_seq == N + 1, "next seq after %u appends", (unsigned)N);
  /* The newest TOWERLOG_SLOTS records are all present, and the oldest 500 are gone. */
  towerlog_t again;
  CHECK(towerlog_open(&again, io()) == 0, "reopen");
  CHECK(again.next_seq == N + 1, "resume continues at seq %u, got %u", (unsigned)(N + 1), (unsigned)again.next_seq);
  CHECK(again.next_slot == l.next_slot, "resume at the same slot");
  uint32_t present = 0, oldest = ~0u;
  for (uint32_t s = 0; s < TOWERLOG_SLOTS; s++) {
    towerlog_rec_t r;
    if (!towerlog_read_slot(&again, s, &r)) continue;
    present++;
    if (r.seq < oldest) oldest = r.seq;
    CHECK(r.khz == sample(r.seq).khz, "record %u content", (unsigned)r.seq);
  }
  /* Entering sector 3 again erased its 128 slots, of which only 500 % 128 were rewritten, so
   * the unwritten tail (12 slots) is lost with it: 1780 remain. */
  CHECK(present == TOWERLOG_SLOTS - (TOWERLOG_PER_SECTOR - 500 % TOWERLOG_PER_SECTOR),
        "1780 records remain after the wrap, got %u", (unsigned)present);
  CHECK(oldest > 500, "oldest kept record is not one of the first 500 (seq %u)", (unsigned)oldest);
  /* Appending after the resume still gives the next sequence number, and never writes over data. */
  towerlog_rec_t r = sample(N + 1);
  CHECK(towerlog_append(&again, &r) == 0 && r.seq == N + 1, "append after resume");
  CHECK(erases > 0, "sectors were erased on entry");
}

static void test_torn_write(void) {
  memset(flash, 0xFF, sizeof flash);
  towerlog_t l;
  towerlog_open(&l, io());
  for (uint32_t n = 1; n <= 10; n++) {
    towerlog_rec_t r = sample(n);
    towerlog_append(&l, &r);
  }
  /* A power cut after 20 bytes of record 11: the slot is programmed, but its CRC is wrong. */
  uint8_t raw[TOWERLOG_REC_SIZE];
  towerlog_rec_t r = sample(11);
  r.seq = 11;
  towerlog_encode(&r, raw);
  memcpy(flash + 10 * TOWERLOG_REC_SIZE, raw, 20);
  towerlog_t t;
  CHECK(towerlog_open(&t, io()) == 0, "open with a torn slot");
  CHECK(t.next_seq == 11, "torn record 11 is not counted, next seq is 11, got %u", (unsigned)t.next_seq);
  CHECK(!t.erased_garbage, "a torn record after valid ones is not garbage erase");
  towerlog_rec_t next = sample(11);
  CHECK(towerlog_append(&t, &next) == 0 && next.seq == 11, "append skips the torn slot");
  CHECK(t.next_slot == 12, "the torn slot 10 was skipped, the record went to slot 11");
  uint32_t valid = 0;
  for (uint32_t s = 0; s < TOWERLOG_SLOTS; s++) {
    towerlog_rec_t x;
    if (towerlog_read_slot(&t, s, &x)) valid++;
  }
  CHECK(valid == 11, "11 valid records, got %u", (unsigned)valid);
}

static void test_garbage_start(void) {
  for (uint32_t i = 0; i < FLASH_BYTES; i++) flash[i] = (uint8_t)(i * 37 + 11);
  erases = 0;
  towerlog_t g;
  CHECK(towerlog_open(&g, io()) == 0, "open garbage");
  CHECK(g.erased_garbage, "garbage with no valid record is erased");
  CHECK(erases == TOWERLOG_SECTORS, "garbage erased once, all %u sectors (got %d)", TOWERLOG_SECTORS, erases);
  CHECK(g.next_seq == 1 && g.next_slot == 0, "fresh after the erase");
  erases = 0;
  towerlog_t again;
  towerlog_open(&again, io());
  CHECK(erases == 0 && !again.erased_garbage, "a clean partition is not erased again");
}

static void test_blank_only(void) {
  memset(flash, 0xFF, sizeof flash);
  erases = 0;
  towerlog_t b;
  towerlog_open(&b, io());
  CHECK(erases == 0 && !b.erased_garbage, "a blank partition is not erased");
}

/* Writes a ring of 1000 records, so a dump holds a clean, unwrapped ring for the Python round trip.
 * towerlog_gen DUMP.bin EXPECTED.txt: the raw partition, and each record as a text line. */
static int gen(const char *dump, const char *expected) {
  memset(flash, 0xFF, sizeof flash);
  towerlog_t l;
  towerlog_open(&l, io());
  FILE *e = fopen(expected, "w");
  if (!e) return 1;
  for (uint32_t n = 1; n <= 1000; n++) {
    towerlog_rec_t r = sample(n);
    towerlog_append(&l, &r);
    fprintf(e, "%u %u %u %u %u %u %u %d %d %u %u %u\n", (unsigned)n, r.type, r.city, (unsigned)r.unix_s,
            (unsigned)r.uptime_s, (unsigned)r.khz, r.cell_id, r.snr_x10, r.level_x10, r.carrier, r.busy, r.hits);
  }
  fclose(e);
  FILE *f = fopen(dump, "wb");
  if (!f) return 1;
  fwrite(flash, 1, sizeof flash, f);
  fclose(f);
  return 0;
}

int main(int argc, char **argv) {
  if (argc == 3) return gen(argv[1], argv[2]);
  test_encode();
  test_wrap_and_resume();
  test_torn_write();
  test_garbage_start();
  test_blank_only();
  if (failures) {
    fprintf(stderr, "towerlog_test: %d failure(s)\n", failures);
    return 1;
  }
  printf("towerlog_test: all passed\n");
  return 0;
}
