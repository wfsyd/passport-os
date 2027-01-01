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
const int BODY_Y = 24, FOOTER_Y = 304;
const float BAR_FULL_DB = 30.0f;
const int BAR_X = 86, BAR_W = 64;

int page = 0;   // 0 Frequencies, 1 4G cells

void header() {
  display_fill_rect(0, 0, DISPLAY_W, 16, BG);
  display_text(0, 0, page == 0 ? "FREQUENCIES" : "4G CELLS", DISPLAY_FONT_SMALL, WHITE, BG);
  char saved[16];
  snprintf(saved, sizeof saved, "saved %u", scan_saved());
  display_text(DISPLAY_W - 8 * (int)strlen(saved), 0, saved, DISPLAY_FONT_SMALL, DIM, BG);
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

// One heading per carrier, then its licensed blocks, lowest frequency first: the range, a strength
// bar, dB above noise, the busy share, and the number of 4G cells heard there.
void frequency_page() {
  scan_block_t blocks[SCAN_MAX_BLOCKS];
  int n = scan_blocks(blocks, SCAN_MAX_BLOCKS);
  int y = BODY_Y;
  display_text(152, y, " dB busy 4G", DISPLAY_FONT_SMALL, DIM, BG);
  for (int k = 0; k < SCAN_CARRIERS; k++) {
    display_text(0, y, CARRIER_NAMES[k], DISPLAY_FONT_SMALL, ACCENT[k], BG);
    y += 16;
    for (int i = 0; i < n && y + 16 <= FOOTER_Y - 16; i++) {
      const scan_block_t &b = blocks[i];
      if (b.carrier != k) continue;
      char text[24];
      snprintf(text, sizeof text, "%d-%d", b.from, b.to);
      display_text(8, y, text, DISPLAY_FONT_SMALL, WHITE, BG);
      display_fill_rect(BAR_X, y + 3, BAR_W, 10, TRACK);
      if (b.known) {
        float fraction = std::clamp(b.db / BAR_FULL_DB, 0.0f, 1.0f);
        display_fill_rect(BAR_X, y + 3, (int)(fraction * BAR_W), 10, ACCENT[k]);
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
    y += 6;
  }
}

// The same order: each carrier's confirmed cells, lowest frequency first.
void cells_page() {
  scan_cell_t cells[SCAN_MAX_CELLS];
  int n = scan_cells(cells, SCAN_MAX_CELLS);
  int y = BODY_Y;
  display_text(80, y, "MHz   ID  SNR  AGE", DISPLAY_FONT_SMALL, DIM, BG);
  for (int k = 0; k < SCAN_CARRIERS && y + 16 <= FOOTER_Y - 16; k++) {
    display_text(0, y, CARRIER_NAMES[k], DISPLAY_FONT_SMALL, ACCENT[k], BG);
    y += 16;
    int shown = 0;
    for (int i = 0; i < n && y + 16 <= FOOTER_Y - 16; i++) {
      const scan_cell_t &c = cells[i];
      if (c.carrier != k) continue;
      char row[64];
      bool minutes = c.age_s >= 120;
      snprintf(row, sizeof row, "%13.1f %4d %4.1f %3d%c", (double)c.mhz, c.id, (double)c.snr,
               minutes ? c.age_s / 60 : c.age_s, minutes ? 'm' : 's');
      display_text(0, y, row, DISPLAY_FONT_SMALL, WHITE, BG);
      y += 16;
      shown++;
    }
    if (!shown && y + 16 <= FOOTER_Y - 16) {
      display_text(8, y, "none yet", DISPLAY_FONT_SMALL, DIM, BG);
      y += 16;
    }
    y += 6;
  }
}

}  // namespace

extern "C" void ui_redraw(void) {
  display_fill_rect(0, 16, DISPLAY_W, FOOTER_Y - 16, BG);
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
