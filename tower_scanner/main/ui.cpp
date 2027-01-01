// GPL-3.0. Screen layout for 240x320. Text and bars are drawn line by line; nothing is buffered.
#include "ui.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
extern "C" {
#include "display.h"
#include "scan.h"
}
#include "places.h"

namespace {

const uint16_t BG = 0x0000, WHITE = 0xFFFF, DIM = 0x8C51, TRACK = 0x2104;
// One accent per carrier: Telstra blue, Optus yellow, Vodafone red (CARRIER_NAMES order).
const uint16_t ACCENT[SCAN_CARRIERS] = {0x037F, 0xFEE0, 0xE0E3};
const int BODY_Y = 56, BODY_H = 232, FOOTER_Y = 304;
const float BAR_FULL_DB = 40.0f;

int page = 0;   // 0 Strength, 1 4G cells

void header() {
  display_fill_rect(0, 0, DISPLAY_W, 32, BG);
  display_text(0, 0, scan_city(), DISPLAY_FONT_BIG, WHITE, BG);
  display_text(136, 8, page == 0 ? "STRENGTH" : "4G CELLS", DISPLAY_FONT_SMALL, DIM, BG);
  // Row 32: the progress (at most 20 characters, which fit left of "saved") and the saved count.
  char progress[48], row[21];
  scan_progress(progress, sizeof progress);
  snprintf(row, sizeof row, "%.20s", progress);
  display_fill_rect(0, 32, DISPLAY_W, 16, BG);
  display_text(0, 32, row, DISPLAY_FONT_SMALL, DIM, BG);
  char saved[16];
  snprintf(saved, sizeof saved, "saved %u", scan_saved());
  display_text(160, 32, saved, DISPLAY_FONT_SMALL, WHITE, BG);
}

void footer() {
  display_fill_rect(0, FOOTER_Y, DISPLAY_W, 16, BG);
  display_text(0, FOOTER_Y, "UP page  DOWN city  OK exit", DISPLAY_FONT_SMALL, DIM, BG);
}

void strength_page() {
  scan_strength_t st[SCAN_CARRIERS];
  scan_strength(st);
  for (int k = 0; k < SCAN_CARRIERS; k++) {
    int y = BODY_Y + k * 78;
    display_text(0, y, CARRIER_NAMES[k], DISPLAY_FONT_BIG, ACCENT[k], BG);
    char value[48];
    if (st[k].known) {
      snprintf(value, sizeof value, "%.1f dB @%u", (double)st[k].db, st[k].mhz);
      display_text(136, y + 2, value, DISPLAY_FONT_SMALL, WHITE, BG);
      if (st[k].busy_pct >= 0) snprintf(value, sizeof value, "busy %d%%", st[k].busy_pct);
      else snprintf(value, sizeof value, "busy n/a");
      display_text(136, y + 20, value, DISPLAY_FONT_SMALL, DIM, BG);
    } else {
      display_text(136, y + 2, "measuring", DISPLAY_FONT_SMALL, DIM, BG);
    }
    display_fill_rect(0, y + 40, DISPLAY_W, 16, TRACK);
    float fraction = st[k].known ? std::clamp(st[k].db / BAR_FULL_DB, 0.0f, 1.0f) : 0.0f;
    display_fill_rect(0, y + 40, (int)(fraction * DISPLAY_W), 16, ACCENT[k]);
  }
}

void cells_page() {
  scan_cell_t cells[SCAN_MAX_CELLS];
  int n = scan_cells(cells, SCAN_MAX_CELLS);
  display_text(0, BODY_Y, "    MHz      ID   SNR  AGE", DISPLAY_FONT_SMALL, DIM, BG);
  if (!n) {
    display_text(0, BODY_Y + 24, "no cells yet", DISPLAY_FONT_SMALL, DIM, BG);
    return;
  }
  const int rows = (FOOTER_Y - (BODY_Y + 18)) / 16;
  for (int r = 0; r < n && r < rows; r++) {
    const scan_cell_t &c = cells[r];
    int y = BODY_Y + 18 + r * 16;
    char letter[2] = {CARRIER_NAMES[c.carrier][0], 0};
    display_text(0, y, letter, DISPLAY_FONT_SMALL, ACCENT[c.carrier], BG);
    char rest[64];
    if (c.age_s < 120) snprintf(rest, sizeof rest, "%8.1f %5d %5.1f %3ds", c.mhz, c.id, c.snr, c.age_s);
    else snprintf(rest, sizeof rest, "%8.1f %5d %5.1f %3dm", c.mhz, c.id, c.snr, c.age_s / 60);
    display_text(8, y, rest, DISPLAY_FONT_SMALL, WHITE, BG);
  }
}

}  // namespace

extern "C" void ui_redraw(void) {
  display_fill_rect(0, BODY_Y, DISPLAY_W, BODY_H, BG);
  header();
  if (page == 0) strength_page();
  else cells_page();
  footer();
}

extern "C" void ui_message(const char *line1, const char *line2) {
  display_fill_rect(0, 0, DISPLAY_W, DISPLAY_H, BG);
  display_text(0, 120, line1, DISPLAY_FONT_BIG, WHITE, BG);
  display_text(0, 160, line2, DISPLAY_FONT_SMALL, DIM, BG);
}

extern "C" void ui_toggle_page(void) { page ^= 1; }
