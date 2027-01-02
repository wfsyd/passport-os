// Runs the scanner itself (scan.cpp, scan_modes.cpp, ui.cpp and the finders) against a made-up radio, sky
// and clock, and checks what it says about them. Run from the test/ folder.
//
// The air holds, on towers' clocks that run 27 ppm slower than ours:
//   2165.0 MHz  4G cell 194 of 505-01, from network_samples.bin, with its broadcast in every frame and its
//               network message in one even frame of four (the rest of those hold other things)
//   1812.5 MHz  4G cell 46, sync signals only
//   2142.05 MHz 5G cell 500, every 20 ms
//   2622.5 MHz  Starlink's: cell 77, 24 kHz off frequency, with its level
//   1950 MHz    an Optus phone in bursts
//   40 n MHz    the crystal's own line
// Below 1700 MHz this radio does not follow: it stays where it was, and hears cell 300 at a fixed place.
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <complex>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>
extern "C" {
#include "buttons.h"
#include "console.h"
#include "display.h"
#include "esp_stub.h"
#include "font.h"
#include "receiver.h"
#include "scan.h"
#include "towerlog_flash.h"
#include "ui.h"
}
#include "lte.h"
#include "nr.h"
namespace lt {                                // the makers of test signals, from the finders' own tests
#define main lte_main
#include "reference/lte_test.cpp"
#undef main
// That file brings its own lte.h, whose finder is not used here.
bool lteBegin() { return false; }
int lteFind(const uint32_t *, float, float, float, LteCell *) { return 0; }
}
namespace nt {
#define main nr_main
#include "nr_test.cpp"
#undef main
}
typedef std::complex<double> Z;

// ---- clock, keys, console and restart ---------------------------------------------------------
static int64_t now_;
static std::string said, keys;
static const char *out_dir;
static int64_t key_at;
int64_t esp_timer_get_time(void) { return ++now_; }
void vTaskDelay(unsigned ticks) { now_ += ticks * 1000; }
size_t heap_caps_get_free_size(int) { return 0; }
size_t heap_caps_get_minimum_free_size(int) { return 0; }
void console_init(void) {}
bool console_write_wait(const char *, size_t, unsigned) { return true; }
void console_logf(const char *fmt, ...) {
  char s[300];
  va_list a;
  va_start(a, fmt);
  vsnprintf(s, sizeof s, fmt, a);
  va_end(a);
  said += s;
  said += '\n';
  printf("%8.1f %s\n", now_ / 1e6, s);
}
bool buttons_init(void) { return true; }
button_t buttons_poll(void) { return BUTTON_NONE; }
int buttons_read_mv(void) { return 0; }
static void page_done();
static unsigned floor_mhz;                    // below this (and above 1700) the radio stays there
int console_getc(void) {
  now_ += 3000;                               // stands for the time the finders take
  if (now_ < key_at || keys.empty()) return -1;
  page_done();
  const int k = keys[0];
  if (k == 'e') floor_mhz = 1814;             // the last key but o, so the pages are not upset
  keys.erase(0, 1);
  return k;
}

// ---- the saved log ------------------------------------------------------------------------------
static uint8_t flash[TOWERLOG_SECTOR * TOWERLOG_SECTORS];
static int fr(void *, uint32_t o, void *b, uint32_t n) { memcpy(b, flash + o, n); return 0; }
static int fw(void *, uint32_t o, const void *b, uint32_t n) { memcpy(flash + o, b, n); return 0; }
static int fe(void *, uint32_t o) { memset(flash + o, 255, TOWERLOG_SECTOR); return 0; }
bool towerlog_flash_open(towerlog_t *l) {
  memset(flash, 255, sizeof flash);
  return !towerlog_open(l, {nullptr, sizeof flash, fr, fw, fe});
}

// ---- the radio ----------------------------------------------------------------------------------
static const double PPM = 27;                 // our crystal is this much fast, so cells seem 27 ppm low
static unsigned tuned = 2140;
static uint32_t bank[RECEIVER_MAX_SAMPLES];
static std::mt19937 dice(11);
static std::normal_distribution<float> bell;
static struct Sample { int id, ports, blocks, phich, frame, khz, count, area, cell, country, network; } want;
static std::vector<Z> message;                // the sample at 16 MS/s about its own centre
static double message_pss;                    // where its PSS is, in us

static void load() {
  assert(lteBegin());
  FILE *f = fopen("reference/network_samples.bin", "rb");
  static uint8_t packed[LTE_SAMPLES];
  while (fread(&want, sizeof want, 1, f) == 1 && fread(packed, 1, sizeof packed, f) == sizeof packed) {
    if (want.blocks != 50 || want.ports != 1) continue;
    static uint32_t w[LTE_SAMPLES];
    for (int i = 0; i < LTE_SAMPLES; i++) {
      const int re = ((packed[i] & 15) ^ 8) - 8, im = ((packed[i] >> 4) ^ 8) - 8;
      w[i] = ((uint32_t)(re * 40) & 1023) << 10 | ((uint32_t)(im * 40) & 1023);
      message.push_back(Z(re, im) * 8.0 * std::polar(1.0, -2 * M_PI * want.khz * 1e3 * i / 16e6));
    }
    LteCell c[3];
    assert(lteFind(w, want.khz * 1000.0f, 0, 8000, c) > 0 && c[0].id == want.id);
    message_pss = c[0].at;
    break;
  }
  fclose(f);
  assert(!message.empty());
}

// One half-frame's sync pair, 3 ms at 16 MS/s with the PSS 1000 us in, made once.
static const std::vector<Z> &sync(int id, bool second) {
  static std::map<int, std::vector<Z>> made;
  std::vector<Z> &v = made[id * 2 + second];
  if (!v.empty()) return v;
  v.resize(48000);
  const double T = 1 / 15e3, CP = 144 / 30.72e6, at = 1000e-6;
  for (int s = -1; s <= 0; s++) {
    const double start = at + s * (T + CP);
    for (int i = (int)ceil((start - CP) * 16e6); i < (start + T) * 16e6; i++)
      for (int k = -31; k <= 31; k++)
        if (k) v[i] += 2.0 * (s ? Z(lt::sss(id, second, k)) : lt::pss(id % 3, k)) * std::polar(1.0, 2 * M_PI * k * 15e3 * (i / 16e6 - start));
  }
  return v;
}

// Adds part of a signal: from[0] is sent at us (tower time), centred hz from the tuned frequency.
static void add(std::vector<Z> &air, double rate, const std::vector<Z> &from, double us, double t0, double hz, double gain) {
  for (size_t i = 0; i < air.size(); i++) {
    const double t = t0 + i / rate * 1e6, at = (t - us) * 16;
    if (at < 0 || at >= from.size()) continue;
    air[i] += gain * from[(size_t)at] * std::polar(1.0, fmod(2 * M_PI * hz * t * 1e-6, 2 * M_PI));
  }
}

static void cell(std::vector<Z> &air, double rate, int id, double khz, double t0, double phase, double lo, double gain) {
  for (int64_t h = (int64_t)((t0 - phase) / 5000) - 1; h * 5000 + phase < t0 + 2000; h++)
    add(air, rate, sync(id, h & 1), h * 5000 + phase - 1000, t0, khz * 1e3 - lo, gain);
}

void receiver_prepare(void) { now_ += 3000; }
bool receiver_tune(unsigned mhz) { tuned = mhz > 1700 ? std::max(mhz, floor_mhz) : mhz; return true; }
void receiver_gain_manual(unsigned) {}
unsigned receiver_gain_max(void) { return 60; }
const uint32_t *receiver_capture(unsigned n) {
  int64_t at;
  return receiver_capture_at(n, RECEIVER_16_MSPS, 0, &at);
}
const uint32_t *receiver_capture_at(unsigned n, receiver_rate_t r, int64_t when, int64_t *at) {
  now_ += 700;
  if (when > now_ && when - now_ < 20000) now_ = when;
  *at = now_;
  const double rate = r == RECEIVER_40_MSPS ? 40e6 : 16e6, t0 = now_ / (1 + PPM * 1e-6), lo = tuned * 1e6 * (1 + PPM * 1e-6);
  now_ += (int64_t)(n / rate * 1e6) + 300;
  std::vector<Z> air(n);
  const double reach = rate / 2 * 0.95;
  auto hears = [&](double khz, double half) { return fabs(khz * 1e3 - lo) + half < reach; };
  if (tuned < 1700) {
    cell(air, rate, 300, 2e3, t0, 700, 0, 8);
  } else {
    if (hears(2165000, 1e6)) {                // the cell with everything: 10 ms frames from 300 us on
      for (int64_t f = (int64_t)((t0 - 2300) / 10000); f * 10000 + 300 < t0 + 2000; f++) {
        const double start = f * 10000 + 300;
        const int number = (int)((want.frame + f) & 1023);
        static std::map<int, std::vector<Z>> openings;
        std::vector<Z> &o = openings[number];
        if (o.empty()) {
          if (openings.size() > 40) openings.clear();
          std::vector<Z> &v = openings[number];
          v.resize(16000);
          lt::phich = want.phich;
          lt::frameStart(v, want.id, want.blocks == 50 ? 3 : 2, want.ports, number, 20, 0, 200e-6);
        }
        add(air, rate, openings[number], start - 200, t0, 2165e6 - lo, 1);
        if ((number & 7) == (want.frame & 7)) add(air, rate, message, start + 5000 - message_pss, t0, 2165e6 - lo, 1);
        else add(air, rate, sync(want.id, true), start + 5000 - 1000, t0, 2165e6 - lo, 1);
      }
    }
    if (hears(1812500, 1e6)) cell(air, rate, 46, 1812500, t0, 1900, lo, 1);
    if (hears(2622500, 1e6)) cell(air, rate, 77, 2622524, t0, 3100, lo, 1);
    if (hears(2142050, 1e6)) {
      static std::vector<Z> five;
      if (five.empty()) {
        five.resize(16000);
        nt::tower(five, 500, 30, 0, 300e-6);
      }
      for (int64_t k = (int64_t)(t0 / 20000) - 1; k * 20000 < t0 + 2000; k++) add(air, rate, five, k * 20000 + 7000, t0, 2142.05e6 - lo, 1);
    }
  }
  // Steady things: the crystal's lines, flat carriers, a phone's bursts.
  std::vector<std::pair<double, double>> tones;
  if (tuned >= 1700) {
    const double line = round(lo / 40e6) * 40e6 * (1 + PPM * 1e-6);
    if (fabs(line - lo) < rate / 2 * 0.98) tones.push_back({line - lo, 4});
    auto band = [&](double from, double to, double rms) {
      for (double f = from * 1e6; f < to * 1e6; f += 90e3)
        if (fabs(f - lo) < reach) tones.push_back({f - lo, rms});
    };
    band(2160.5, 2169.5, 0.8);              // well below the cell, or its message drowns
    band(2135, 2149, 1.5);
    if (r == RECEIVER_40_MSPS && tuned == 2625) band(2620.5, 2624.5, 1);
    if (now_ / 7000 % 3 == 0) band(1947, 1952, 4);
  }
  for (auto &t : tones) {
    Z p = std::polar(t.second, dice() % 6283 / 1000.0);
    const Z turn = std::polar(1.0, 2 * M_PI * t.first / rate);
    for (Z &v : air) { v += p; p *= turn; }
  }
  auto q = [](double v) { return (uint32_t)lrint(fmin(511, fmax(-512, v))) & 1023; };
  const double noise = 8 * sqrt(rate / 16e6);
  for (unsigned i = 0; i < n; i++) bank[i] = q(air[i].imag() + 10 + noise * M_SQRT1_2 * bell(dice)) | q(air[i].real() + 20 + noise * M_SQRT1_2 * bell(dice)) << 10;
  return bank;
}

// ---- the screen ---------------------------------------------------------------------------------
static uint16_t fb[DISPLAY_H][DISPLAY_W];
static bool clipped;
void display_fill_rect(int x, int y, int w, int h, uint16_t c) {
  if (x < 0 || y < 0 || x + w > DISPLAY_W || y + h > DISPLAY_H) { clipped = true; return; }
  for (int j = y; j < y + h; j++) std::fill(fb[j] + x, fb[j] + x + w, c);
}
int display_text(int x, int y, const char *t, display_font_t f, uint16_t fg, uint16_t bg) {
  const int cw = f ? FONT_BIG_W : FONT_SMALL_W, ch = f ? FONT_BIG_H : FONT_SMALL_H;
  for (; *t; t++, x += cw) {
    if (x + cw > DISPLAY_W || y + ch > DISPLAY_H) { clipped = true; break; }
    for (int r = 0; r < ch; r++)
      for (int c = 0; c < cw; c++) fb[y + r][x + c] = (f ? FONT_BIG[*t - 32][r] >> (15 - c) & 1 : FONT_SMALL[*t - 32][r] >> (7 - c) & 1) ? fg : bg;
  }
  return x;
}

// ---- the run ------------------------------------------------------------------------------------
static void page_done() {
  // How long to stay on each page after this key, in seconds.
  static const std::map<char, int> STAY = {{'1', 1}, {'5', 100}, {'6', 60}, {'7', 60}, {'8', 500}, {'e', 900}, {'o', 1}};
  ui_redraw();
  if (out_dir) {
    char path[300];
    snprintf(path, sizeof path, "%s/sim_%d.ppm", out_dir, (int)ui_page() + 1);
    FILE *f = fopen(path, "wb");
    fprintf(f, "P6 %d %d 255\n", DISPLAY_W, DISPLAY_H);
    for (auto &row : fb)
      for (uint16_t p : row) for (int v : {(p >> 11) * 255 / 31, (p >> 5 & 63) * 255 / 63, (p & 31) * 255 / 31}) fputc(v, f);
    fclose(f);
  }
  key_at = now_ + STAY.at(keys[0]) * 1000000LL;
}

static bool heard(const char *text) { return said.find(text) != std::string::npos; }

void esp_restart(void) {
  char s[200];
  auto expect = [&](bool ok, const char *what) {
    printf("%-60s %s\n", what, ok ? "yes" : "NO");
    assert(ok);
  };
  if (FILE *f = fopen("sim_log.bin", "wb")) {
    fwrite(flash, 1, sizeof flash, f);
    fclose(f);
  }
  snprintf(s, sizeof s, "CELL Vodafone 2165.0 %d ", want.id);
  expect(heard(s), "the 2165.0 MHz cell was confirmed");
  snprintf(s, sizeof s, "WIDTH 2165.0 %d is 10.0 MHz, %d antennas", want.id, want.ports);
  expect(heard(s), "its width and antennas were read");
  snprintf(s, sizeof s, "NET 2165.0 %d is %d-%02d, %d sharing, area %d, tower %d ", want.id, want.country, want.network, want.count, want.area, want.cell >> 8);
  expect(heard(s), "its network, area and tower were read");
  scan_nr_t nr[SCAN_MAX_NR];
  const int n = scan_nr(nr, SCAN_MAX_NR);
  expect(n == 1 && nr[0].khz == 2142050 && nr[0].id == 500 && nr[0].carrier == 1, "one 5G cell, at the right place");
  scan_pass_t pass[SCAN_MAX_PASSES];
  expect(scan_passes(pass, SCAN_MAX_PASSES) >= 1 && pass[0].id == 77 && pass[0].khz == 2622500 && fabsf(pass[0].shift_khz - 24) < 1, "Starlink's cell, and its shift");
  expect(scan_phone(1).level >= 2 && scan_phone(1).mhz >= 1946 && scan_phone(1).mhz <= 1952 && scan_phone(2).level == 1, "phones on Optus, none on Vodafone");
  scan_test_t t[SCAN_MAX_TESTS];
  const int tests = scan_tests(t, SCAN_MAX_TESTS);
  for (int i = 0; i < tests; i++) {
    printf("  %d-%d: done %d, %.1f dB, verdict %d, %d cells\n", t[i].from, t[i].to, t[i].done, t[i].db, t[i].tuned, t[i].cells);
    if (t[i].from < 1700) expect(t[i].done && t[i].tuned == TUNED_NO && !t[i].cells, "where the radio does not follow: no sign");
    if (t[i].from == 1805) expect(t[i].tuned == TUNED_PROVEN && t[i].id == 46 && t[i].khz == 1812500, "1805-1820 proven by its cell");
    if (t[i].from == 2302) expect(t[i].done && t[i].tuned == TUNED_LIKELY && !t[i].cells, "2300 likely: the line moved");
  }
  float line, beside;
  size_t from = said.find("EDGE 1814 pass 1:");
  expect(from != std::string::npos && sscanf(&said[from], "EDGE 1814 pass 1: 1800 %f dB (beside %f)", &line, &beside) == 2 && line > 6 && beside < 2, "the line where it should be at 1814");
  from = said.find("EDGE 1812 pass 1:");
  expect(from != std::string::npos && sscanf(&said[from], "EDGE 1812 pass 1: 1800 %f dB (beside %f)", &line, &beside) == 2 && line < 2, "and not at 1812");
  expect(said.find("tunings 111", said.find("EDGECELL 1812.5 46 ")) != std::string::npos, "the 1812.5 MHz cell from all three");
  expect(!clipped, "nothing fell off the screen");
  exit(0);
}

int main(int argc, char **argv) {
  out_dir = argc > 1 ? argv[1] : nullptr;
  load();
  keys = "56781eo";
  key_at = 200000000;                         // the 4G pages first
  assert(scan_init());
  scan_run();
}
