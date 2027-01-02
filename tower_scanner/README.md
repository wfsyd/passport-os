# Towers: LTE cell and carrier strength scanner (ESP32-C3)

Receive-only. It tunes the radio, reads the synchronisation signals that every LTE tower sends so
phones can lock on, and shows which cells it hears and how strong each block of frequencies is. It transmits
nothing and joins no network. UP and DOWN step through eight pages:

1. **Compare**: one summary for each carrier.
2. **Frequencies**: each carrier's licensed blocks, with strength, busy share and 4G cells heard.
3. **4G cells**: MHz, cell ID, channel width, antennas, SNR, age.
4. **Networks**: whose each 4G cell is, with its area and tower number, read from the cell itself.
5. **5G cells**: those with 15 kHz spacing, in the same blocks as 4G.
6. **Starlink**: the level of its phone service's two channels, and a list of passes.
7. **Phones nearby**: how busy phones are on each carrier. It sees that something sends, not who or what.
8. **Test**: every block the carriers hold, from 700 to 3500 MHz: can this radio really tune there?

The first four share one scan. The others listen in their own way, only while they are shown.
Every confirmed cell and each block's strength is also saved to a ring in the `towerlog`
partition (see "Saved log"), and the header shows how many records are saved.

This is a separate image (`towers`) for the passport-os badge. It blanks `otadata` first thing, so
any reset (crash, power cut, OK button, 60 minutes without a key) boots passport-os again.
The scanner never writes, initialises or erases NVS, SPIFFS or any partition except `otadata` and
`towerlog`.

**Status:** builds with ESP-IDF v6.2 and the host tests pass. All eight pages
have run on a Passport (see "Device results"). 5G has found nothing there yet, and the phones page has not been
compared with a known phone.

## Licences and credits

All code here is GPL-3.0 (see `LICENSE`). The parts taken from other projects keep their notices:

- **ESP-SDR** (https://github.com/ESPARGOS/esp-sdr), GPL-3.0, commit 1e8715f: the ESP32-C3 capture
  path (`components/receiver/receiver.c`, `sram_guard.ld`), and the PHY hooks in
  `rx_recalibration.{c,h}`, `rx_calibration_state.c`, `rx_gain_verify.c`, `rx_gain_force.h`, `rx_lo.h`.
  The register sequence and reserved bank are unchanged. Changed: the wait for a set time is part of the
  critical section, a 40 MS/s rate, and the divided LO from 1804 MHz and not 1842.
- **tower-compare** (https://github.com/justinmclean/esp32-tower-compare), GPL-3.0: the cell finder
  (`components/lte/lte.{h,cpp}`), the network reader (`network.{h,cpp}`) and the 5G finder (`nr.{h,cpp}`), all
  rewritten in integers and for 64 KB of working memory; `main/starlink.h` and `main/phones.{h,cpp}`; the
  logic of its pages (`main/scan_modes.cpp`); the Australian licence table (`main/places.h`), the integer FFT and
  DC tracker (`main/spectrum*`), and the noise and percentile method of its strength measure.
  The originals are in `test/reference/` so the tests can run them.
- **passport-os** (`components/bsp`), MIT, Copyright (c) 2026 FoloToy: the ST7789 initialisation
  sequence, pins, inversion and backlight (`components/display/display.c`), and the button voltage
  windows (`components/buttons/buttons.c`). The MIT notice is kept in those files.
- **DejaVu Sans Mono**, rendered by `scripts/gen_font.py` into `components/display/font_mono.c`. The
  DejaVu Fonts licence is free (derived from Bitstream Vera): use, copy, modify and redistribute
  with the notice kept. The glyphs are 8x16 and 16x32 bitmaps.

## Layout

| Path | What |
| --- | --- |
| `main/main.cpp` | `app_main`: blank `otadata` first, start the console, buttons, screen, radio |
| `main/scan.cpp` | strength sweeps, cell passes, crystal learning, alias rejection, round loop, keys |
| `main/scan_modes.cpp` | the 5G, Starlink, phones and test pages |
| `main/tuned.h` | did the radio tune where it was told? |
| `main/ui.cpp` | the pages, drawn line by line |
| `main/console.c` | USB Serial/JTAG log lines, the keys u, d, o and l; the dump waits for the buffer, bounded |
| `main/busy.c` | busy share of a block, from the survey (tower-compare's Activity, see "Busy") |
| `main/towerlog.c` | the saved-log ring: 32-byte records, CRC-16, pure C, no ESP-IDF |
| `main/towerlog_flash.c` | the only code that calls esp_partition, and only for `towerlog` |
| `tools/tower_log.py` | decodes a `towerlog` dump to CSV (stdlib only) |
| `components/receiver` | C3 snapshot engine: 16 MS/s, 16380 samples per snapshot, into 0x3fcb0000 |
| `components/lte` | cell finder; scratch bank use; `lteSearch` asks for key presses between steps |
| `components/display` | ST7789 through esp_lcd, strip drawing |
| `components/buttons` | ADC oneshot with calibration, debounce, ignore a key held at start |
| `scripts/gen_lte_tables.py` | writes `components/lte/lte_tables.h` (twiddles, bit reversal, PSS replicas) |
| `scripts/gen_font.py` | writes `components/display/font_mono.c` |
| `test/` | host tests: LTE (original cases, simulated cells, reference vs scanner), networks, 5G, Starlink, phones, ring, busy, round trip, and `scanner_sim.cpp`: the whole scanner against a made-up radio |
| `partitions.csv` | passport-os table plus `otadata` (0x620000), `towerlog` (0x622000, 0xE000) and `towers` (0x630000, 0xD0000) |

## Build and test

```
idf.py set-target esp32c3 && idf.py build        # ESP-IDF v6.2; out: build/towers.bin
make -C test                                     # host tests (C, C++17, python3 stdlib)
```

Reading the saved log off the badge (the COM port is the badge's; the scanner does not need to stop):

```
esptool --chip esp32c3 --port COMx read-flash 0x622000 0xE000 towerlog.bin
python3 tools/tower_log.py towerlog.bin -o towers.csv          # local time Australia/Sydney
python3 tools/tower_log.py towerlog.bin --tz UTC
```

`--tz` needs time zone data: on Windows, `pip install tzdata` if the zone is not found. Without it
the script prints a message and writes UTC.

Regenerate the tables only if their inputs change:
`python3 scripts/gen_lte_tables.py` (needs numpy) and `python3 scripts/gen_font.py` (needs Pillow).

## Memory (ESP32-C3, 400 KB SRAM)

- The capture engine takes the whole bank 0x3fca0000-0x3fcc0000. Static data and code end below it;
  `sram_guard.ld` fails the link otherwise.
- Scratch, 0x3fca0000-0x3fcaE004: `x`, `spectrum`, `work` and the energy table (57 KB). Rewritten at
  every snapshot; nothing in it survives a capture.
- Samples, 0x3fcb0000-0x3fcc0000: the capture engine's 16380 words.
- Flash constants: twiddles, bit-reversal, PSS replicas for bins -499..499 (about 36 KB in flash).
- Heap: about 110 KB above 0x3fcc0000. The strength table (7 KB) and the display strip (15 KB, DMA)
  are allocated once at start.

Measured from the build (ESP-IDF v6.2, `-Os`, with `-O2` for the decoders and the loop): `towers.bin` 688,352
bytes (0xA80E0; limit 0xD0000 = 851,968); `_bss_end` 0x3fc99230, 28 KB below 0x3fca0000. The heap also holds the
5G replicas (15 KB), a network message in parts (7 KB) and the spectra of pages 5 to 8 (6 KB).

## Behaviour

- UP and DOWN step through the pages, OK restarts into passport-os. The carrier names and the blocks to
  visit come from the Sydney/Melbourne licence list; console key `c` moves to another city's list.
  Console keys `u`, `d`, `o` do the same as the buttons, and `1` to `8` go to a page. Key `e` tests the radio
  from 1811 to 1830 MHz and looks for 4G cells in 1805-1820 (`EDGE` lines, about 20 minutes). Log lines go to the USB Serial/JTAG console with zero
  timeouts, so they are dropped, never waited for, when no PC is attached.
- Log lines: `STRENGTH <carrier> <dB> <MHz>`, `CELL <carrier> <MHz> <ID> snr=<dB> hits=<n>`,
  `TIMING find=<ms> ms`, `HEAP free=<n> min=<n>` (once per round), `NOISE`, `ROUND`, `OVERLOAD`,
  `IDLE`, `START`.
- Strength: for each licensed block, tune to its middle, take 8 snapshots at a fixed manual gain
  (three quarters of the PHY maximum, reduced only on overload), and use the 90th percentile of
  each 312.5 kHz column over time, averaged as power. Noise is the lower of the medians at 2230,
  2265 and 2720 MHz, as tower-compare measures it.
- Busy: see "Busy" below. `busy=` on the STRENGTH line and the busy column are the
  block's figure; `busy=na` or `-` when the block is too weak to tell.
- Saved log: see below. `saved N` on both pages is the number of valid records in the ring.
- Cells: for each listed centre (block middles, the licence-list kHz values, and Sydney's 1835.3 and
  1845.3 MHz), 40 snapshots spread over the 5 ms sync period. Each candidate carrier within 5.5 MHz
  of the tuned frequency is searched, with looser limits than tower-compare's (see `lte.h`). A cell
  is shown after two hits within 10 s, or three further apart, with the same ID on the same centre
  and sync pairs a whole number of 5 ms periods apart. That keeps the looser limits' false hits out.
- Width, antennas and network: once a cell is confirmed, snapshots are aimed at its frames, whose timing is then known
  to a few microseconds. Width and antennas come from the broadcast at the start of a frame (8 tries a visit, 64 in
  all), the network from a message in the middle of every other one (3 a visit, 24 in all). Both have checksums.
- Strength is measured again every 30 s, between centres.
- 5G: 27 snapshots cover the 20 ms between sync signals, for each 10 MHz or so of every block at 3 dB or more.
- Starlink: levels at 40 MS/s, then a search within 60 kHz, as satellites move. Telstra's towers use the same
  block in Sydney: a cell is Starlink's only if its network reads 505-11.
- Phones: six snapshots on each of seven hops, at 40 MS/s and a fixed middle gain.
- Crystal: starts at -27 ppm (the hint); the median of the residual over the last 16 confirmed cells
  is used. The search is +-8 kHz. After two rounds with nothing confirmed, alternate rounds search
  +-45 kHz.
- Alias rule: a cell with the same ID about 16 MHz away (15.5 to 16.5 MHz) is compared by peak level,
  and the weaker is dropped.
- Idle: 60 minutes without a key returns to passport-os.
- Key `l` on the console prints every saved record as CSV between `LOGBEGIN` and `LOGEND`. Each
  line waits up to 200 ms for the USB buffer and the whole dump is bounded at 60 s, so a PC that
  stops reading cannot hang the scanner. The dump is run between captures, never during one.

## The test of every frequency

Strength alone proves nothing: a radio that did not follow still hears something. For each block the page shows:

- **cell N** (green): a repeating 4G cell was decoded there, and again from two other tunings, which puts it at that
  frequency. This is the proof.
- **likely** (yellow): the 40 MHz crystal's faint line on multiples of 40 MHz moved as it should between two tunings.
- **no sign** (red): no such line, though it was seen at two or more of 1840, 2160 and 2640 MHz, which work.
- **unproven** (grey): nothing to tell by.

Each visit measures the level, looks for the line and searches 30 of the block's possible channel centres
(multiples of 100 kHz) with the strict limits. Half of the visits go to 1805-1820 and 2300 MHz, which are the
likeliest to be new. 3500 MHz is 5G only, in a form this decoder can't read, so only its level and the line are
tried. The radio is known to work from 1814 to 2686 MHz (measured on a badge, see "Device results"). ESP-SDR accepts other frequencies without a promise.
Carriers are from ACMA's public pages; `?` marks blocks whose holder was not found.

## Saved log

- Partition `towerlog` (0x622000, 0xE000): 14 sectors of 4 KB, 1792 slots of 32 bytes, used as a ring.
- Record (little-endian): magic 0x54, version 1, type (1 cell, 2 strength, and 3 to 9 as `main/towerlog.h` lists), city index, seq (u32),
  unix time (u32, 0 if the clock was never set), uptime seconds (u32), kHz (u32), cell ID (u16,
  0xFFFF for strength), SNR x10 (i16, 0x7FFF if none), level x10 (i16: cell peak dBFS, or strength
  dB above noise), carrier (u8), busy percent (u8, 255 unknown), hits (u16), CRC-16/CCITT-FALSE over
  the first 30 bytes (u16).
- A cell is logged when first confirmed (two hits), then again at most every 5 minutes while it is
  still heard. Each block's strength is logged at most every 5 minutes.
- Records are queued while a capture runs and written between captures (and before any restart).
- Ring: the oldest sector is erased when a write enters it. On start the newest valid sequence is
  found, so torn or blank records are skipped. A partition with garbage and no valid record is erased
  once. A sector is erased once per 128 records written into it; the erase time is not measured here.

## Clock

The scanner never sets the clock. `time(NULL)` is used if it is after 2026-01-01 UTC, else 0.
ESP-IDF (v6.2 and v5.5.3) keeps the boot time in the RTC store registers `RTC_CNTL_STORE2/3`
(`RTC_BOOT_TIME_LOW/HIGH_REG`, `esp_rom/esp32c3/include/esp32c3/rom/rtc.h`), written by
`esp_time_impl_set_boot_time` only when `CONFIG_ESP_TIME_FUNCS_USE_RTC_TIMER` is set. The default in
both versions is `LIBC_TIME_SYSCALL_USE_RTC_HRT`, which selects that option, and the built sdkconfig
has it set. The registers are expected to survive a software reset, so the time is right only if
something set the clock earlier (passport-os, for example). Seen working on hardware when started from passport-os or by a USB reset, but not checked for
whether a power-on clears them; if they are clear, the time is 0 and the log has no times.

## Busy

Busy is tower-compare's `Activity::result` (`firmware/src/activity.h`), run on this scanner's survey.
Per column (312.5 kHz, 10 bins) over the block, the 90th percentile of its 120 cells gives the top
level; the cells within 4 dB of the top, as a share of all cells in columns that are 9 dB or more
above the noise, are the share. Busy = (share - 0.385) / (0.975 - 0.385), clipped to 0..1. The
thresholds are tower-compare's and are not re-derived on air. Differences from tower-compare:

- 16 MS/s: columns are 10 bins of 31.25 kHz (312.5 kHz, as tower-compare's); the block is 51 columns.
- A cell is 2 FFTs (64 us, as tower-compare's 5 FFTs at 40 MS/s). A survey gives 120 cells per column
  (8 snapshots of 15), against 144 for tower-compare.
- The DC columns left out are 25 and 26 (625 kHz), as tower-compare's two centre columns either side.
- Each block keeps its last busy figure; a survey of its centre sets it.

Limits: 120 cells in about 8 ms at one centre is a short sample of a busy signal; a block with a
carrier that is on for part of a minute can read high or low. The measure has been checked only on
synthetic tones and synthetic cell levels (`test/busy_test.cpp`), not on a tower.

## Deviations from the specification

- No CAPPHASE code (ESP-SDR's default is OFF, so it never delays a trigger here).
- A snapshot is 1.02 ms, so 12 snapshots 417 us apart cannot all be taken. Each one starts on its
  own phase of the 5 ms grid and they are taken back to back; the phases cover the period.
- Tuning takes integer MHz (the receiver API). Centres at a fraction of a MHz are reached by offset.
- Strength and busy use 16 MS/s (the scanner's sample rate), so they cover +-8 MHz of each tuning.
  Block edges beyond about 7.5 MHz from the tuned middle are not measured. Not tower-compare's 40 MS/s
  Activity class; see "Busy" for the differences.
- Saved log (requested as a ring of fixed records) is in `towerlog`; the partition is the one
  addition to the specification's partition table, and the scanner writes only that and `otadata`.
- The cells page shows as many rows as fit (14); the table keeps 24 cells, including pending ones.
- `lteFind` keeps its original signature; `lteSearch` adds the key checks, looser limits and TDD.
- Left out of tower-compare: its city button, screenshots (there is no picture in memory to send), the SD card (the
  saved log stands in, and `tower_log.py --sky` writes what its `starlink_orbits.py` reads) and touch.
- tower-compare's `replicaEnergy` is set per root in its loop but used after it, so only the last
  root's value is used for all three. That quirk is kept, so the results match the original.

## Device results (1 January 2027, indoors, Sydney)

- Two 15 minute scans and two shorter ones with no crash, watchdog reset or USB drop. Return to
  passport-os by `o` works. Free heap stays at 62 KB.
- Levels were 1 to 10 dB above noise, so the busy figure stayed unknown throughout.
- One 4G cell was confirmed (ID 71 at 2659.8 MHz), in two of the scans. The last scan confirmed none.
  The PC decoder found five in earlier captures from the same badge, from far more snapshots.
- Those scans decoded in software floats: 1.5 s per snapshot and carrier, 4 to 7 minutes a round.
  The decoder is integer since: 61 ms on the badge, 68 s a round. In 10 minutes at the same place it
  confirmed cells 124 and 55 (2165.0 MHz) and 71 (2659.8 MHz), and two doubtful ones, 374 and 335,
  under the two-hit rule used then. With the
  present rule, 14 minutes, mostly on battery, confirmed cell 71 (105 hits), 124 (58), 46 (1857.5 MHz,
  29), 398 and 335 (both 2155.0 MHz, 6 and 4). Cell 374 did not come back. Busy read 48 to 80% on
  2165.0 MHz, the only block above its 9 dB limit.

## Device results, all pages (2 January 2027, same place)

Build 19f5f2b, 53 minutes, no crash and no failed allocation. Lowest free heap 47 KB.

- **4G cells:** width and antennas read on the first try for 140 (2155.0 MHz, 10 MHz, 4), 124 (2165.0, 10 MHz, 2) and
  71 (2659.8, 20 MHz, 4); cell 46 (1857.5, 15 MHz, 2) took 17 tries.
- **Networks:** 140 and 71 are 505-01, tower 528607; 124 is 505-03, tower 21612. 0.4 to 0.6 s a try. Cell 46 was half read.
- **5G:** nothing in one pass of 12 blocks. 0.7 to 1.1 s a look.
- **Starlink:** five cells of 505-11 at 2622.5 and 2627.5 MHz in two minutes, with Doppler shifts that change.
- **Phones:** a snapshot takes 1.0 ms. Not compared with a known phone.
- **Test of every frequency** (219 visits). The crystal's line moved as it should in 160 of 162 tries on the blocks from 1834 to
  2686 MHz and their checks, at 5 to 17 dB. It was never there (1.3 dB at most) in 99 tries at 764-766, 794-796, 874-876,
  954-956, 1804-1806 (55 tries) and 3604-3606 MHz, so the radio most likely does not tune there.
  - 1805-1820 MHz was judged from 1804 and 1806 only, and every scan until then tuned to 1813 MHz for it. See below.
  - 2302-2400 MHz tunes, and was the strongest block (up to 13.7 dB), but no 4G cell was found. Wi-Fi next
    to its top end may be part of that level.
  - No cell was proven on this page, not even those that page 1 found minutes before: it gives each channel
    far less time. "0 cells" there is not proof that none exists.
- The gain only ever goes down after an overload (55 to 39 in this run) and is not raised again.

**The low end, and Telstra 1800** (key `e`, same day). Long means at 1811 to 1830 MHz, four passes: at 1814 MHz the line of
1800 MHz stood 4.2 to 4.4 dB where it should, and at 1813, 1812 and 1811 MHz it did not show at all. So the radio tunes from
1814 MHz up (PLL 2176.8 MHz). Scans had tuned to 1813 MHz for 1805-1820 and found nothing; from 1815, 1817 and 1819 MHz
the cells 455 (21 times in step) and 113 (9 times) were decoded at 1812.5 MHz in 300 snapshots. Cell 455 is 15 MHz wide with
4 antennas. The scanner now hears this block from 1815 MHz.
In a normal 15 minute scan after that, 455 was the cell found most often (39 hits), with five others on three carriers; its
network name was not read, and 113 was not confirmed.

## Risks to check on the device

1. The radio must start with no NVS (`CONFIG_ESP_WIFI_NVS_ENABLED=n`,
   `CONFIG_ESP_PHY_CALIBRATION_AND_DATA_STORAGE=n`). Look for `tuned ... gain max` and a first
   `STRENGTH` line; if the radio does not start the screen shows "Radio not started".
2. The heap below 0x3fca0000 is about 28 KB, and the rest starts at 0x3fcc0000. The display strip (15 KB, DMA) and the strength table (7 KB) are
   allocated once at start; check that both succeed (a failed strip leaves the screen blank).
3. `lteFind` runs in integers, as the C3 has no FPU. `TIMING find=` shows the cost. Each cell pass
   may take seconds; the page updates between them.
4. Button reads are interleaved with display transfers. If the ADC drifts during SPI traffic, keys
   may be missed; the UI only reads between transfers.
5. `otadata` is erased before anything else. If that erase fails, the next reset will not return to
   passport-os. The firmware logs nothing in that case, because the console is not yet up.
6. The USB Serial/JTAG logs use zero timeouts. Confirm they appear with a PC attached and that nothing
   stalls without one.
7. `vTaskDelay(1)` in the key poll keeps the idle task running. Confirm no task watchdog fires during
   long `lteFind` calls.
8. Panel settings come from passport-os for its own panel; a different panel needs its own.
9. Busy has not been checked on air. Compare `busy` with a known-busy and a known-idle carrier before
   using it for anything.
10. The clock: check that `unix` in the CSV is right after a power cut (0 or an old date means the
   RTC store was lost). The dump's local times are only as good as that clock.
11. The saved log erases one sector on every 128 records written. Check that the towerlog flash is
   not written at an unexpected rate (the `LOG` line at start shows the records found).
