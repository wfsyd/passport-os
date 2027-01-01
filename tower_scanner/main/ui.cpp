// GPL-3.0. Screen pages for 240x320. Text and bars are drawn line by line; nothing is buffered.
#include "ui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
extern "C" {
#include "display.h"
#include "scan.h"
}
#include "places.h"

namespace {

const uint16_t BG = 0x0000, WHITE = 0xFFFF, DIM = 0x8C51, TRACK = 0x2104;
const uint16_t GREEN = 0x07E0, YELLOW = 0xFFE0, RED = 0xF800;
// One accent per carrier: Telstra blue, Optus yellow, Vodafone red (CARRIER_NAMES order).
const uint16_t ACCENT[SCAN_CARRIERS] = {0x037F, 0xFEE0, 0xE0E3};
const int BODY_Y = 24, BODY_END = 288, LAST_ROW = 272, FOOTER_Y = 304;
const float BAR_FULL_DB = 30.0f, SUMMARY_FULL_DB = 40.0f;
const int BAR_X = 86, BAR_W = 64;

const char *const TITLES[PAGE_COUNT] = {"COMPARE", "FREQUENCIES", "4G CELLS", "NETWORKS",
                                        "5G CELLS", "STARLINK", "PHONES NEARBY", "TEST: CAN IT TUNE?"};

int page = PAGE_COMPARE;

void put(int x, int y, const char *s, uint16_t fg) { display_text(x, y, s, DISPLAY_FONT_SMALL, fg, BG); }

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

// A bar on its track; fraction 0 to 1.
void bar(int x, int y, int w, int h, float fraction, uint16_t colour) {
  display_fill_rect(x, y, w, h, TRACK);
  display_fill_rect(x, y, (int)(clamp01(fraction) * w), h, colour);
}

// Seconds under 2 minutes, then minutes, then hours: "42s", "3m", "2h".
void age_text(char *out, int size, int age_s) {
  if (age_s < 120) snprintf(out, size, "%ds", age_s);
  else if (age_s < 7200) snprintf(out, size, "%dm", age_s / 60);
  else snprintf(out, size, "%dh", age_s / 3600);
}

void header() {
  display_fill_rect(0, 0, DISPLAY_W, 16, BG);
  const char *title = TITLES[page];
  put(0, 0, title, WHITE);
  int title_end = 8 * (int)strlen(title);
  char saved[24];
  snprintf(saved, sizeof saved, "saved %u", scan_saved());
  int saved_x = DISPLAY_W - 8 * (int)strlen(saved);
  put(saved_x, 0, saved, DIM);
  // The page number only if it clears the title.
  char num[16];
  snprintf(num, sizeof num, "%d/%d", page + 1, PAGE_COUNT);
  int num_x = saved_x - 8 - 8 * (int)strlen(num);
  if (num_x >= title_end + 8) put(num_x, 0, num, DIM);
}

void footer() {
  // Row 288: what the scanner is doing. Row 304: the keys.
  char progress[48], row[31];
  scan_progress(progress, sizeof progress);
  snprintf(row, sizeof row, "%.30s", progress);
  display_fill_rect(0, BODY_END, DISPLAY_W, 16, BG);
  put(0, BODY_END, row, DIM);
  display_fill_rect(0, FOOTER_Y, DISPLAY_W, 16, BG);
  put(0, FOOTER_Y, "UP/DOWN page        OK exit", DIM);
}

// Each carrier's summary: name, strongest block's strength, busy share, and its 4G cells.
void compare_page() {
  scan_block_t blocks[SCAN_MAX_BLOCKS];
  int n = scan_blocks(blocks, SCAN_MAX_BLOCKS);
  scan_cell_t cells[SCAN_MAX_CELLS];
  int nc = scan_cells(cells, SCAN_MAX_CELLS);
  for (int k = 0; k < SCAN_CARRIERS; k++) {
    int y = BODY_Y + 88 * k;
    display_text(0, y, CARRIER_NAMES[k], DISPLAY_FONT_BIG, ACCENT[k], BG);
    int best = -1;
    double wsum = 0, bsum = 0;   // busy share, weighted by block width
    for (int i = 0; i < n; i++) {
      const scan_block_t &b = blocks[i];
      if (b.carrier != k) continue;
      if (b.known && (best < 0 || b.db > blocks[best].db)) best = i;
      if (b.busy_pct >= 0) {
        double w = b.to - b.from;
        wsum += w;
        bsum += w * b.busy_pct;
      }
    }
    int cell_count = 0;
    for (int i = 0; i < nc; i++)
      if (cells[i].carrier == k) cell_count++;

    char text[24];
    bar(0, y + 36, 150, 12, best >= 0 ? blocks[best].db / SUMMARY_FULL_DB : 0.0f, ACCENT[k]);
    if (best >= 0) {
      snprintf(text, sizeof text, "%3.0f dB", (double)blocks[best].db);
      put(160, y + 36, text, WHITE);
    } else {
      put(160, y + 36, "-- dB", DIM);
    }

    if (wsum > 0) {
      int pct = (int)(bsum / wsum + 0.5);
      bar(0, y + 52, 150, 12, pct / 100.0f, YELLOW);
      snprintf(text, sizeof text, "%d%% busy", pct);
      put(160, y + 52, text, WHITE);
    } else {
      bar(0, y + 52, 150, 12, 0.0f, YELLOW);
      put(160, y + 52, "too weak", DIM);
    }

    char line[40];
    if (best >= 0)
      snprintf(line, sizeof line, "%d-%d MHz, %d 4G cell%s", blocks[best].from, blocks[best].to, cell_count,
               cell_count == 1 ? "" : "s");
    else
      snprintf(line, sizeof line, "%d 4G cell%s", cell_count, cell_count == 1 ? "" : "s");
    put(0, y + 68, line, DIM);
  }
}

// One heading per carrier, then its licensed blocks, lowest frequency first: the range, a strength
// bar, dB above noise, the busy share, and the number of 4G cells heard there.
void frequency_page() {
  scan_block_t blocks[SCAN_MAX_BLOCKS];
  int n = scan_blocks(blocks, SCAN_MAX_BLOCKS);
  int y = BODY_Y;
  put(152, y, " dB busy 4G", DIM);
  for (int k = 0; k < SCAN_CARRIERS; k++) {
    if (k) y += 2;
    if (y + 16 > BODY_END) break;
    put(0, y, CARRIER_NAMES[k], ACCENT[k]);
    y += 16;
    for (int i = 0; i < n && y + 16 <= BODY_END; i++) {
      const scan_block_t &b = blocks[i];
      if (b.carrier != k) continue;
      char text[24];
      snprintf(text, sizeof text, "%d-%d", b.from, b.to);
      put(8, y, text, WHITE);
      display_fill_rect(BAR_X, y + 3, BAR_W, 10, TRACK);
      if (b.known) {
        float fraction = std::clamp(b.db / BAR_FULL_DB, 0.0f, 1.0f);
        display_fill_rect(BAR_X, y + 3, (int)(fraction * BAR_W), 10, ACCENT[k]);
        snprintf(text, sizeof text, "%3.0f", (double)std::max(b.db, 0.0f));
        put(152, y, text, WHITE);
        if (b.busy_pct >= 0) snprintf(text, sizeof text, "%3d%%", b.busy_pct);
        else snprintf(text, sizeof text, "   -");
        put(184, y, text, b.busy_pct >= 0 ? WHITE : DIM);
        if (b.cells) {
          snprintf(text, sizeof text, "%2d", b.cells);
          put(224, y, text, WHITE);
        }
      }
      y += 16;
    }
  }
}

// Each carrier's confirmed 4G cells, lowest frequency first. Cells not heard for over a minute are dim.
void cells_page() {
  scan_cell_t cells[SCAN_MAX_CELLS];
  int n = scan_cells(cells, SCAN_MAX_CELLS);
  int y = BODY_Y;
  char head[40];
  snprintf(head, sizeof head, "%8s %4s %3s %1s %4s %4s", "MHz", "ID", "BW", "A", "SNR", "AGE");
  put(0, y, head, DIM);
  y += 16;
  for (int k = 0; k < SCAN_CARRIERS; k++) {
    if (y + 16 > BODY_END) break;
    put(0, y, CARRIER_NAMES[k], ACCENT[k]);
    y += 16;
    int shown = 0;
    for (int i = 0; i < n && y + 16 <= BODY_END; i++) {
      const scan_cell_t &c = cells[i];
      if (c.carrier != k) continue;
      char bw[8], ant[12], age[16], row[80];
      if (c.width_mhz > 0) snprintf(bw, sizeof bw, "%3.0f", (double)c.width_mhz);
      else snprintf(bw, sizeof bw, "  -");
      if (c.ports > 0) snprintf(ant, sizeof ant, "%d", c.ports);
      else snprintf(ant, sizeof ant, "-");
      age_text(age, sizeof age, c.age_s);
      snprintf(row, sizeof row, "%8.1f %4d %3s %1s %4.1f %4s", (double)c.mhz, c.id, bw, ant, (double)c.snr,
               age);
      put(0, y, row, c.age_s > 60 ? DIM : WHITE);
      y += 16;
      shown++;
    }
    if (!shown && y + 16 <= BODY_END) {
      put(8, y, "none yet", DIM);
      y += 16;
    }
  }
}

// The network code, e.g. "505-01"; the digits are 2 unless the cell says more.
void net_code(char *out, int size, int country, int network, int digits) {
  snprintf(out, size, "%d-%0*d", country, digits > 0 ? digits : 2, network);
}

// The network's name if it is one of the four we know; else just the code.
void net_name(char *out, int size, int country, int network, int digits) {
  char code[16];
  net_code(code, sizeof code, country, network, digits);
  const char *name = nullptr;
  if (country == 505 && network == 1) name = "Telstra";
  else if (country == 505 && network == 2) name = "Optus";
  else if (country == 505 && network == 3) name = "Vodafone";
  else if (country == 505 && network == 11) name = "Starlink";
  if (name) snprintf(out, size, "%s %s", code, name);
  else snprintf(out, size, "%s", code);
}

// Two rows a cell: the network, the MHz and the cell ID; then the tracking area and tower.
void networks_page() {
  scan_cell_t cells[SCAN_MAX_CELLS];
  int n = scan_cells(cells, SCAN_MAX_CELLS);
  if (n == 0) {
    put(8, BODY_Y, "no cells yet", DIM);
    return;
  }
  int y = BODY_Y;
  for (int i = 0; i < n; i++) {
    const scan_cell_t &c = cells[i];
    int rows = c.net_count ? 2 : 1;
    if (y + 16 * rows > BODY_END) break;
    char name[32], row[80];
    if (c.net_count == 0) {
      snprintf(name, sizeof name, "%s", c.trying ? "reading..." : "too weak to read");
    } else if (c.net_count == 1) {
      net_name(name, sizeof name, c.net[0].country, c.net[0].network, c.net[0].digits);
    } else {
      char first[16];
      net_code(first, sizeof first, c.net[0].country, c.net[0].network, c.net[0].digits);
      snprintf(name, sizeof name, "%s+%0*d", first, c.net[1].digits > 0 ? c.net[1].digits : 2,
               c.net[1].network);
    }
    snprintf(row, sizeof row, "%-17s%7.1f %4d", name, (double)c.mhz, c.id);
    put(0, y, row, ACCENT[std::clamp(c.carrier, 0, SCAN_CARRIERS - 1)]);
    if (c.net_count) {
      char area[40];
      snprintf(area, sizeof area, "area %d  tower %u-%d", c.area, (unsigned)c.tower, c.sector);
      put(0, y + 16, area, DIM);
    }
    y += 16 * rows + 2;
  }
}

// Each carrier's 5G cells, lowest frequency first; the carrier comes from the licence list.
void nr_page() {
  scan_nr_t nr[SCAN_MAX_NR];
  int n = scan_nr(nr, SCAN_MAX_NR);
  int y = BODY_Y;
  if (n == 0) {
    put(0, y, "None yet. A full look takes", WHITE);
    put(0, y + 16, "several minutes.", WHITE);
  } else {
    char head[40];
    snprintf(head, sizeof head, "%9s %4s %4s %4s %4s", "MHz", "ID", "dB", "SNR", "AGE");
    put(0, y, head, DIM);
    y += 16;
    for (int k = 0; k < SCAN_CARRIERS; k++) {
      if (y + 16 > LAST_ROW) break;
      put(0, y, CARRIER_NAMES[k], ACCENT[k]);
      y += 16;
      int shown = 0;
      for (int i = 0; i < n && y + 16 <= LAST_ROW; i++) {
        const scan_nr_t &c = nr[i];
        if (c.carrier != k) continue;
        char age[16], row[80];
        age_text(age, sizeof age, c.age_s);
        snprintf(row, sizeof row, "%9.2f %4d %4.0f %4.1f %4s", (double)c.khz / 1000.0, c.id, (double)c.db,
                 (double)c.snr, age);
        put(0, y, row, WHITE);
        y += 16;
        shown++;
      }
      if (!shown && y + 16 <= LAST_ROW) {
        put(8, y, "none yet", DIM);
        y += 16;
      }
    }
  }
  put(0, LAST_ROW, "Carrier from licence list", DIM);
}

// One Starlink channel: 2 px a point, newest on the right, 40 px high for 20 dB, green from 3 dB.
void star_graph(int y, int channel) {
  char label[16];
  snprintf(label, sizeof label, "%.1f MHz", channel ? 2627.5 : 2622.5);
  put(0, y, label, WHITE);
  float now = 0;
  bool have = scan_star_level(channel, 0, &now);
  char current[16];
  if (have) snprintf(current, sizeof current, "%+.1f dB", (double)now);
  else snprintf(current, sizeof current, "-- dB");
  put(DISPLAY_W - 8 * (int)strlen(current), y, current, have && now >= 3 ? GREEN : DIM);
  const int gy = y + 16, gh = 40;
  display_fill_rect(0, gy, SCAN_HISTORY * 2, gh, TRACK);
  for (int age = 0; age < SCAN_HISTORY; age++) {
    float db = 0;
    if (!scan_star_level(channel, age, &db)) continue;
    int h = (int)(clamp01(db / 20.0f) * gh + 0.5f);
    if (h <= 0) continue;
    display_fill_rect((SCAN_HISTORY - 1 - age) * 2, gy + gh - h, 2, h, db >= 3 ? GREEN : DIM);
  }
}

// Both Starlink channels, then the passes: age, MHz, ID, dB, shift, network.
void starlink_page() {
  star_graph(BODY_Y, 0);
  star_graph(BODY_Y + 60, 1);
  char head[40];
  snprintf(head, sizeof head, "%3s %6s %5s %3s %3s %3s", "age", "MHz", "ID", "dB", "kHz", "net");
  put(0, 148, head, DIM);
  int y = 164;
  scan_pass_t passes[SCAN_MAX_PASSES];
  int n = scan_passes(passes, SCAN_MAX_PASSES);
  if (n == 0) {
    put(0, y, "Nothing yet. Best outdoors", WHITE);
    put(0, y + 16, "under open sky.", DIM);
    return;
  }
  for (int i = 0; i < n && y + 16 <= BODY_END; i++) {
    const scan_pass_t &p = passes[i];
    char age[16], id[12], net[8], row[80];
    age_text(age, sizeof age, p.age_s);
    if (p.id < 0) snprintf(id, sizeof id, "no ID");
    else snprintf(id, sizeof id, "%5d", p.id);
    if (p.country == 0) snprintf(net, sizeof net, "-");
    else if (p.country == 505 && p.network == 1) snprintf(net, sizeof net, "TLS");
    else if (p.country == 505 && p.network == 2) snprintf(net, sizeof net, "OPT");
    else if (p.country == 505 && p.network == 3) snprintf(net, sizeof net, "VOD");
    else if (p.country == 505 && p.network == 11) snprintf(net, sizeof net, "STL");
    else snprintf(net, sizeof net, "oth");
    snprintf(row, sizeof row, "%3s %6.1f %5s %3.0f %+3.0f %3s", age, (double)p.khz / 1000.0, id, (double)p.db,
             (double)p.shift_khz, net);
    put(0, y, row, WHITE);
    y += 16;
  }
}

// Each carrier's phone sending: level, busy share, last burst, how many at once, and a history graph.
void phones_page() {
  static const char *const LEVELS[4] = {"learning", "quiet", "some", "busy"};
  for (int k = 0; k < SCAN_CARRIERS; k++) {
    int y = BODY_Y + 76 * k;
    scan_phone_t p = scan_phone(k);
    put(0, y, CARRIER_NAMES[k], ACCENT[k]);
    put(72, y, LEVELS[std::clamp(p.level, 0, 3)], WHITE);
    if (p.at_least >= 2) put(152, y, "2+ phones", WHITE);

    float busy = clamp01(p.busy);
    bar(0, y + 19, 190, 10, busy, YELLOW);
    char pct[8];
    snprintf(pct, sizeof pct, "%3d%%", (int)(busy * 100 + 0.5f));
    put(200, y + 16, pct, WHITE);

    if (p.mhz == 0) {
      put(0, y + 32, "no burst yet", DIM);
    } else {
      char age[16], burst[64];
      age_text(age, sizeof age, p.age_s);
      snprintf(burst, sizeof burst, "%d MHz %+.0f dB %s ago", p.mhz, (double)p.db, age);
      put(0, y + 32, burst, WHITE);
    }

    const int gy = y + 48, gh = 24;
    display_fill_rect(0, gy, SCAN_HISTORY * 2, gh, TRACK);
    for (int age = 0; age < SCAN_HISTORY; age++) {
      int v = std::clamp(scan_phone_history(k, age), 0, 255);
      if (v == 0) continue;
      int h = (v * gh + 127) / 255;
      display_fill_rect((SCAN_HISTORY - 1 - age) * 2, gy + gh - h, 2, h, ACCENT[k]);
    }
  }
  if (scan_phone_overloaded()) put(0, LAST_ROW, "Very strong: may be ghosts", YELLOW);
  else put(0, LAST_ROW, "Fewest at once, not a total", DIM);
}

// Every test block: range, carrier, dB, and what the radio proved about it.
void test_page() {
  scan_test_t tests[SCAN_MAX_TESTS];
  int n = scan_tests(tests, SCAN_MAX_TESTS);
  put(8, 16, "MHz", DIM);
  put(120, 16, "c", DIM);
  put(144, 16, "dB", DIM);
  put(168, 16, "result", DIM);
  if (n == 0) {
    put(8, 32, "no tests", DIM);
    return;
  }
  int y = 32;
  for (int i = 0; i < n && y + 16 <= BODY_END; i++) {
    const scan_test_t &t = tests[i];
    if (t.running) put(0, y, ">", WHITE);
    char range[32], db[8];
    snprintf(range, sizeof range, "%d-%d", t.from, t.to);
    put(8, y, range, WHITE);
    if (t.carrier >= 0 && t.carrier < SCAN_CARRIERS) {
      char letter[2] = {"TOV"[t.carrier], 0};
      put(120, y, letter, ACCENT[t.carrier]);
    } else {
      put(120, y, "?", DIM);
    }
    if (t.done) {
      snprintf(db, sizeof db, "%4d", std::clamp((int)lroundf(t.db), -99, 999));
      put(128, y, db, WHITE);
    }
    if (!t.done) {
      put(168, y, "...", DIM);
    } else if (t.tuned == TUNED_PROVEN) {
      char verdict[16];
      snprintf(verdict, sizeof verdict, "cell %d", t.id);
      put(168, y, verdict, GREEN);
    } else if (t.tuned == TUNED_LIKELY) {
      put(168, y, "likely", YELLOW);
    } else if (t.tuned == TUNED_NO) {
      put(168, y, "no sign", RED);
    } else {
      put(168, y, "unproven", DIM);
    }
    y += 15;
  }
}

}  // namespace

extern "C" void ui_redraw(void) {
  display_fill_rect(0, 16, DISPLAY_W, BODY_END - 16, BG);
  header();
  switch (page) {
    case PAGE_COMPARE: compare_page(); break;
    case PAGE_FREQUENCIES: frequency_page(); break;
    case PAGE_CELLS: cells_page(); break;
    case PAGE_NETWORKS: networks_page(); break;
    case PAGE_NR: nr_page(); break;
    case PAGE_STARLINK: starlink_page(); break;
    case PAGE_PHONES: phones_page(); break;
    case PAGE_TEST: test_page(); break;
    default: break;
  }
  footer();
}

extern "C" void ui_message(const char *line1, const char *line2) {
  display_fill_rect(0, 0, DISPLAY_W, DISPLAY_H, BG);
  display_text(0, 120, line1, DISPLAY_FONT_BIG, WHITE, BG);
  display_text(0, 160, line2, DISPLAY_FONT_SMALL, DIM, BG);
}

// Steps to the next page (+1) or the one before (-1), round and round.
extern "C" void ui_step_page(int by) { page = ((page + by) % PAGE_COUNT + PAGE_COUNT) % PAGE_COUNT; }

extern "C" scan_page_t ui_page(void) { return (scan_page_t)page; }
