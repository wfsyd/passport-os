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
const int BODY_Y = 48, FOOTER_Y = 304;
const float BAR_FULL_DB = 30.0f;
const int BAR_X = 86, BAR_W = 64;

int page = 0;   // 0 Frequencies, 1 4G cells

void header() {
  display_fill_rect(0, 0, DISPLAY_W, 32, BG);
  display_text(0, 0, page == 0 ? "FREQUENCIES" : "4G CELLS", DISPLAY_FONT_SMALL, WHITE, BG);
  char saved[16];
  snprintf(saved, sizeof saved, "saved %u", scan_saved());
  display_text(DISPLAY_W - 8 * (int)strlen(saved), 0, saved, DISPLAY_FONT_SMALL, DIM, BG);
  // Row 16: the colours, which stand for the carriers on both pages.
  int x = 0;
  for (int k = 0; k < SCAN_CARRIERS; k++) x = display_text(x, 16, CARRIER_NAMES[k], DISPLAY_FONT_SMALL, ACCENT[k], BG) + 16;
}

void footer() {
  // Row 288: what the scanner is doing. Row 304: the keys.
  char progress[48], row[31];
  scan_progress(progress, sizeof progress);
  snprintf(row, sizeof row, "%.30s", progress);
  display_fill_rect(0, FOOTER_Y, DISPLAY_W, 16, BG);
  display_text(0, FOOTER_Y - 16, row, DISPLAY_FONT_SMALL, DIM, BG);
  display_text(0, FOOTER_Y, "UP/DOWN page        OK exit", DISPLAY_FONT_SMALL, DIM, BG);
}

// The name people use for a band: its frequency in MHz.
const char *band_name(int band) { return band == 3 ? "1800 MHz" : band == 1 ? "2100 MHz" : band == 7 ? "2600 MHz" : "other"; }

// One row per licensed block, lowest frequency first, under a heading per band:
// the range in the carrier's colour, a strength bar, dB above noise, the busy share, and the number of 4G cells heard there.
void frequency_page() {
  scan_block_t blocks[SCAN_MAX_BLOCKS];
  int n = scan_blocks(blocks, SCAN_MAX_BLOCKS);
  int y = BODY_Y - 8, band = -1;
  for (int i = 0; i < n && y + 32 <= FOOTER_Y; i++) {
    const scan_block_t &b = blocks[i];
    if (b.band != band) {
      band = b.band;
      display_text(0, y, band_name(band), DISPLAY_FONT_SMALL, WHITE, BG);
      if (i == 0) display_text(152, y, " dB busy 4G", DISPLAY_FONT_SMALL, DIM, BG);
      y += 16;
    }
    char text[24];
    snprintf(text, sizeof text, "%d-%d", b.from, b.to);
    display_text(8, y, text, DISPLAY_FONT_SMALL, ACCENT[b.carrier], BG);
    display_fill_rect(BAR_X, y + 3, BAR_W, 10, TRACK);
    if (b.known) {
      float fraction = std::clamp(b.db / BAR_FULL_DB, 0.0f, 1.0f);
      display_fill_rect(BAR_X, y + 3, (int)(fraction * BAR_W), 10, ACCENT[b.carrier]);
      snprintf(text, sizeof text, "%3.0f", (double)std::max(b.db, 0.0f));
      display_text(152, y, text, DISPLAY_FONT_SMALL, WHITE, BG);
      if (b.busy_pct >= 0) snprintf(text, sizeof text, "%3d%%", b.busy_pct);
      else snprintf(text, sizeof text, "   -");
      display_text(184, y, text, DISPLAY_FONT_SMALL, b.busy_pct >= 0 ? WHITE : DIM, BG);
      if (b.cells) {
        snprintf(text, sizeof text, "%2d", b.cells);
        display_text(224, y, text, DISPLAY_FONT_SMALL, WHITE, BG);
      }
    }
    y += 16;
  }
}

void cells_page() {
  scan_cell_t cells[SCAN_MAX_CELLS];
  int n = scan_cells(cells, SCAN_MAX_CELLS);
  display_text(0, BODY_Y, "     MHz    ID   SNR  AGE", DISPLAY_FONT_SMALL, DIM, BG);
  if (!n) {
    display_text(0, BODY_Y + 24, "no cells yet", DISPLAY_FONT_SMALL, DIM, BG);
    return;
  }
  const int rows = (FOOTER_Y - 16 - (BODY_Y + 18)) / 16;
  for (int r = 0; r < n && r < rows; r++) {
    const scan_cell_t &c = cells[r];
    char rest[64];
    bool minutes = c.age_s >= 120;
    snprintf(rest, sizeof rest, "%8.1f %5d %5.1f %3d%c", c.mhz, c.id, c.snr, minutes ? c.age_s / 60 : c.age_s, minutes ? 'm' : 's');
    display_text(0, BODY_Y + 18 + r * 16, rest, DISPLAY_FONT_SMALL, ACCENT[c.carrier], BG);
  }
}

}  // namespace

extern "C" void ui_redraw(void) {
  display_fill_rect(0, 32, DISPLAY_W, FOOTER_Y - 32, BG);
  header();
  if (page == 0) frequency_page();
  else cells_page();
  footer();
}

extern "C" void ui_message(const char *line1, const char *line2) {
  display_fill_rect(0, 0, DISPLAY_W, DISPLAY_H, BG);
  display_text(0, 120, line1, DISPLAY_FONT_BIG, WHITE, BG);
  display_text(0, 160, line2, DISPLAY_FONT_SMALL, DIM, BG);
}

extern "C" void ui_toggle_page(void) { page ^= 1; }
