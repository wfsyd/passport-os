// Host renderer for the screen pages: fake scan data, a 240x320 framebuffer, and a PPM per page.
// Build: g++ -O1 -std=c++17 -Wall -Wextra -Imain -Icomponents/display test/mock/ui_mock.cpp main/ui.cpp
//        components/display/font_mono.c   Run: ui_mock OUTDIR   (exit 1 if anything was clipped)
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
extern "C" {
#include "display.h"
#include "font.h"
#include "scan.h"
#include "ui.h"
}
#include "places.h"

static uint16_t fb[DISPLAY_H][DISPLAY_W];
static bool empty_set = false;   // the "empty" data set: nothing heard, nothing read
static bool clipped = false;

extern "C" void display_fill_rect(int x, int y, int w, int h, uint16_t c) {
  if (x < 0 || y < 0 || x + w > DISPLAY_W || y + h > DISPLAY_H) {
    fprintf(stderr, "CLIPPED rect %d,%d %dx%d\n", x, y, w, h);
    clipped = true;
  }
  for (int j = y; j < y + h && j < DISPLAY_H; j++)
    for (int i = x; i < x + w && i < DISPLAY_W; i++)
      if (j >= 0 && i >= 0) fb[j][i] = c;
}

extern "C" int display_text(int x, int y, const char *t, display_font_t f, uint16_t fg, uint16_t bg) {
  int cw = f ? FONT_BIG_W : FONT_SMALL_W, ch = f ? FONT_BIG_H : FONT_SMALL_H;
  int n = (int)strlen(t);
  if (x + n * cw > DISPLAY_W || y + ch > DISPLAY_H) {
    fprintf(stderr, "CLIPPED '%s' at %d,%d\n", t, x, y);
    clipped = true;
    if (y + ch > DISPLAY_H) return x;
    n = (DISPLAY_W - x) / cw;
  }
  for (int i = 0; i < n; i++) {
    int g = t[i] - 32;
    for (int r = 0; r < ch; r++)
      for (int c = 0; c < cw; c++) {
        bool on = f ? (FONT_BIG[g][r] >> (15 - c)) & 1 : (FONT_SMALL[g][r] >> (7 - c)) & 1;
        fb[y + r][x + i * cw + c] = on ? fg : bg;
      }
  }
  return x + n * cw;
}

extern "C" const char *scan_city(void) { return "Syd/Melb"; }
extern "C" unsigned scan_saved(void) { return empty_set ? 0 : 148; }
extern "C" void scan_progress(char *o, int s) { snprintf(o, s, empty_set ? "idle" : "cells 7/16 2145.0 MHz"); }

extern "C" int scan_blocks(scan_block_t *o, int) {
  // Sydney/Melbourne's 13 blocks. busy -1 where too weak to tell.
  static const float db[13] = {5, 12, 8, 4, 3, 9, 11, 13, 3, 6, 14, 7, 2};
  static const int busy[13] = {-1, 34, -1, -1, -1, 21, 46, 58, -1, -1, 63, -1, 9};
  static const int cells[13] = {0, 2, 1, 0, 0, 0, 1, 1, 0, 0, 1, 0, 0};
  const Place &p = PLACES[1];
  for (int i = 0; i < p.count; i++) {
    const Block &b = p.blocks[i];
    o[i].carrier = b.carrier;
    o[i].band = b.band;
    o[i].from = b.from;
    o[i].to = b.to;
    o[i].known = !empty_set;
    o[i].db = empty_set ? 0 : db[i];
    o[i].busy_pct = empty_set ? -1 : busy[i];
    o[i].cells = empty_set ? 0 : cells[i];
  }
  return p.count;
}

static scan_cell_t mk_cell(int carrier, float mhz, int id, float snr, int age_s, float width, int ports,
                           int net_count, int area, uint32_t tower, int sector, bool trying) {
  scan_cell_t c;
  memset(&c, 0, sizeof c);
  c.carrier = carrier;
  c.mhz = mhz;
  c.id = id;
  c.snr = snr;
  c.hits = 3;
  c.age_s = age_s;
  c.width_mhz = width;
  c.ports = ports;
  c.net_count = net_count;
  c.area = area;
  c.tower = tower;
  c.sector = sector;
  c.trying = trying;
  return c;
}

extern "C" int scan_cells(scan_cell_t *o, int) {
  if (empty_set) return 0;
  scan_cell_t c[] = {
      mk_cell(2, 1835.3f, 55, 6.1f, 42, 10, 2, 1, 1234, 12345, 2, false),
      mk_cell(2, 1845.3f, 57, 5.2f, 40, 10, 4, 2, 65534, 1048575, 255, false),
      mk_cell(1, 1857.5f, 46, 5.8f, 95, 0, 0, 0, 0, 0, 0, true),
      mk_cell(0, 2155.0f, 140, 7.9f, 12, 20, 4, 1, 4100, 33001, 1, false),
      mk_cell(0, 2659.8f, 71, 4.7f, 180, 0, 0, 0, 0, 0, 0, false),
      mk_cell(1, 2680.0f, 1007, -3.8f, 3, 10, 1, 1, 5, 9, 0, false),
      mk_cell(0, 123456.0f, 9, -1.2f, 61, 5, 2, 1, 7, 77, 3, false),
      mk_cell(2, 2165.0f, 124, 4.9f, 310, 10, 2, 1, 65534, 1048575, 255, false),
  };
  // Shared cell: 505-01 and 505-03; the network read from the cell.
  c[1].net[0] = {505, 1, 2};
  c[1].net[1] = {505, 3, 2};
  c[0].net[0] = {505, 3, 2};
  c[3].net[0] = {505, 1, 2};
  c[5].net[0] = {505, 2, 2};
  c[6].net[0] = {999, 1, 2};
  c[7].net[0] = {505, 3, 2};
  int n = (int)(sizeof c / sizeof c[0]);
  memcpy(o, c, sizeof c);
  return n;
}

extern "C" int scan_nr(scan_nr_t *o, int) {
  if (empty_set) return 0;
  scan_nr_t v[] = {
      {0, 78, 3600000, 42, 8.5f, -3.0f, 22},
      {0, 78, 123456000, 1007, -3.2f, 12.0f, 140},   // 6-digit MHz
      {1, 78, 3750240, 7, 2.5f, 5.0f, 8000},
      {2, 78, 3650500, 500, 0.0f, 0.0f, 59},
  };
  int n = (int)(sizeof v / sizeof v[0]);
  memcpy(o, v, sizeof v);
  return n;
}

extern "C" int scan_passes(scan_pass_t *o, int) {
  if (empty_set) return 0;
  scan_pass_t v[] = {
      {4, 30, 2622500, -1, 11.2f, 0.4f, 505, 11, 2},
      {95, 40, 2627500, 312, 4.2f, -3.1f, 505, 11, 2},
      {3700, 20, 2622500, 400, 7.0f, 12.6f, 505, 1, 2},
      {50, 25, 2627500, 812, 9.9f, -12.0f, 0, 0, 0},
      {7500, 10, 2622500, -1, 3.0f, 0.0f, 999, 3, 2},
      {10, 15, 2627500, 999, 2.5f, 1.0f, 505, 2, 2},
  };
  int n = (int)(sizeof v / sizeof v[0]);
  memcpy(o, v, sizeof v);
  return n;
}

extern "C" bool scan_star_level(int channel, int age, float *db) {
  if (empty_set) return false;
  if (age >= 50 && age <= 53) return false;   // a gap in the history
  // Ranges from -3 to 23 dB, so the top is clipped at 20 dB on the graph.
  *db = 6 + 9 * sinf(age * 0.25f + channel * 1.3f) + (age % 17 == 0 ? 8.0f : 0.0f);
  return true;
}

extern "C" scan_phone_t scan_phone(int carrier) {
  scan_phone_t p;
  memset(&p, 0, sizeof p);
  if (empty_set) return p;
  static const scan_phone_t v[3] = {
      {3, 0.92f, 12.3f, 1932, 3, 2},
      {2, 0.35f, 6.5f, 1857, 40, 1},
      {1, 0.05f, 2.9f, 2165, 400, 0},
  };
  return v[carrier];
}

extern "C" int scan_phone_history(int carrier, int age) {
  if (empty_set) return 0;
  double v = 128 + 110 * sin(age * 0.13 + carrier * 2.0);
  return v < 0 ? 0 : v > 255 ? 255 : (int)v;
}

extern "C" bool scan_phone_overloaded(void) { return !empty_set; }

extern "C" int scan_tests(scan_test_t *o, int) {
  // Tests as run: done, proven, likely, no, unknown, running, not yet run.
  scan_test_t v[] = {
      {"700", 703, 748, -1, false, true, 4.2f, TUNED_UNKNOWN, 0, 0, 0},
      {"850", 814, 849, 0, false, true, 9.1f, TUNED_PROVEN, 3, 55, 0},
      {"900", 890, 915, 2, false, true, 2.0f, TUNED_NO, 0, 0, 0},
      {"1800", 1805, 1820, 0, false, true, 11.0f, TUNED_LIKELY, 0, 0, 0},
      {"1800", 1820, 1835, 2, false, true, 12.4f, TUNED_PROVEN, 5, 120, 0},
      {"2100", 2110, 2125, 2, false, true, 3.0f, TUNED_NO, 0, 0, 0},
      {"2600", 2620, 2630, 0, true, false, 0, TUNED_UNKNOWN, 0, 0, 0},
      {"2600", 2630, 2650, 0, false, false, 0, TUNED_UNKNOWN, 0, 0, 0},
      {"2600", 2650, 2670, 0, false, true, 7.0f, TUNED_PROVEN, 2, 71, 2659800},
      {"2600", 2670, 2690, 1, false, true, 2.2f, TUNED_LIKELY, 0, 0, 0},
      {"3500", 123456, 123470, -1, false, true, -1.5f, TUNED_NO, 0, 0, 0},
      {"3500", 3400, 3600, -1, false, false, 0, TUNED_UNKNOWN, 0, 0, 0},
  };
  int n = (int)(sizeof v / sizeof v[0]);
  for (int i = 0; i < n; i++) {
    if (empty_set) {   // nothing run yet
      v[i].done = false;
      v[i].running = false;
      v[i].tuned = TUNED_UNKNOWN;
    }
    o[i] = v[i];
  }
  return n;
}

extern "C" void scan_run(void) {}
extern "C" bool scan_init(void) { return true; }

static void dump(const char *path) {
  FILE *f = fopen(path, "wb");
  if (!f) {
    fprintf(stderr, "cannot write %s\n", path);
    clipped = true;
    return;
  }
  fprintf(f, "P6 %d %d 255\n", DISPLAY_W, DISPLAY_H);
  for (auto &row : fb)
    for (uint16_t p : row) {
      unsigned char b[3] = {(unsigned char)((p >> 11) * 255 / 31), (unsigned char)(((p >> 5) & 63) * 255 / 63),
                            (unsigned char)((p & 31) * 255 / 31)};
      fwrite(b, 1, 3, f);
    }
  fclose(f);
}

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: ui_mock OUTDIR\n");
    return 2;
  }
  static const char *const NAMES[PAGE_COUNT] = {"compare",  "frequencies", "4g_cells", "networks",
                                                "5g_cells", "starlink",    "phones",    "test"};
  for (int s = 0; s < 2; s++) {
    empty_set = s == 1;
    for (int p = 0; p < PAGE_COUNT; p++) {
      ui_redraw();
      char path[512];
      snprintf(path, sizeof path, "%s/%s_%d_%s.ppm", argv[1], empty_set ? "empty" : "full", p + 1, NAMES[p]);
      dump(path);
      ui_step_page(1);
    }
    if (ui_page() != PAGE_COMPARE) {
      fprintf(stderr, "page did not wrap\n");
      clipped = true;
    }
  }
  if (clipped) {
    fprintf(stderr, "FAILED: clipped or unwritable output\n");
    return 1;
  }
  return 0;
}
