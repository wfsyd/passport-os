# Host tests for the scanner: the LTE cell finder, the saved-log ring, the busy measure and the
# log decoder. Needs a C and C++ compiler, and python3 (standard library only).
#   make -C test            (from the tower_scanner folder: make -C test)
CXX ?= c++
CC ?= cc
CXXFLAGS ?= -O2 -std=c++17 -Wall
CFLAGS ?= -O2 -std=c11 -Wall -Werror
LTE := ../components/lte
REF := reference
MAIN := ../main
RX := ../components/receiver/include

.PHONY: all test clean
all: test

# The saved-log ring (pure C, no ESP-IDF): wrap, torn write, garbage start, resume.
towerlog_test: towerlog_test.c $(MAIN)/towerlog.c $(MAIN)/towerlog.h
	$(CC) $(CFLAGS) -I$(MAIN) towerlog_test.c $(MAIN)/towerlog.c -o $@

towerlog_gen: towerlog_test.c $(MAIN)/towerlog.c $(MAIN)/towerlog.h
	$(CC) $(CFLAGS) -I$(MAIN) towerlog_test.c $(MAIN)/towerlog.c -o $@

# The busy measure on 16 MS/s tones and synthetic cell levels. spectrum.c is the scanner's FFT.
spectrum.o: $(MAIN)/spectrum.c $(MAIN)/spectrum.h
	$(CC) -O2 -std=gnu11 -Wall -Werror -I$(MAIN) -I$(RX) -c $(MAIN)/spectrum.c -o $@

busy_test: busy_test.cpp $(MAIN)/busy.c $(MAIN)/busy.h spectrum.o
	$(CXX) -O2 -std=gnu++17 -Wall -Werror -I$(MAIN) -I$(RX) busy_test.cpp $(MAIN)/busy.c spectrum.o -lm -o $@

# 1. The ORIGINAL lte_test.cpp cases, run against the scanner's lte.cpp.
lte_test: $(REF)/lte_test.cpp $(LTE)/lte.cpp $(LTE)/lte.h $(LTE)/lte_tables.h
	$(CXX) $(CXXFLAGS) -I$(LTE) $(REF)/lte_test.cpp $(LTE)/lte.cpp -o $@

# 2. The simulated cells (network_samples.bin) against the scanner's lte.cpp.
network_cells: network_cells.cpp $(LTE)/lte.cpp $(LTE)/lte.h $(LTE)/lte_tables.h
	$(CXX) $(CXXFLAGS) -I$(LTE) network_cells.cpp $(LTE)/lte.cpp -o $@

# Which network a cell belongs to, and the 5G finder, both on made-up towers.
network_test: network_test.cpp $(LTE)/network.cpp $(LTE)/lte.cpp $(wildcard $(LTE)/*.h)
	$(CXX) $(CXXFLAGS) -I$(LTE) network_test.cpp $(LTE)/network.cpp $(LTE)/lte.cpp -o $@

nr_test: nr_test.cpp $(LTE)/nr.cpp $(LTE)/lte.cpp $(wildcard $(LTE)/*.h)
	$(CXX) $(CXXFLAGS) -I$(LTE) nr_test.cpp $(LTE)/nr.cpp $(LTE)/lte.cpp -o $@

# Starlink's levels and passes, phones nearby, and the check that the radio tuned where it was told.
starlink_test: starlink_test.cpp $(MAIN)/starlink.h spectrum.o
	$(CXX) $(CXXFLAGS) -I$(MAIN) -I$(RX) starlink_test.cpp spectrum.o -o $@

phones_test: phones_test.cpp $(MAIN)/phones.cpp $(MAIN)/phones.h
	$(CXX) $(CXXFLAGS) -I$(MAIN) phones_test.cpp $(MAIN)/phones.cpp -o $@

tuned_test: tuned_test.cpp $(MAIN)/tuned.h spectrum.o
	$(CXX) $(CXXFLAGS) -I$(MAIN) -I$(RX) tuned_test.cpp spectrum.o -o $@

# The whole scanner, run against a made-up radio, sky and clock. Takes about a minute.
SIM_CPP := scanner_sim.cpp $(MAIN)/scan.cpp $(MAIN)/scan_modes.cpp $(MAIN)/ui.cpp $(MAIN)/phones.cpp \
  $(LTE)/lte.cpp $(LTE)/network.cpp $(LTE)/nr.cpp
SIM_I := -Imock/esp -I$(MAIN) -I$(LTE) -I$(RX) -I../components/display -I../components/buttons
SIM_O := sim_busy.o sim_towerlog.o sim_font.o spectrum.o
sim_busy.o: $(MAIN)/busy.c
	$(CC) -O2 -std=gnu11 $(SIM_I) -c $< -o $@
sim_towerlog.o: $(MAIN)/towerlog.c
	$(CC) -O2 -std=gnu11 $(SIM_I) -c $< -o $@
sim_font.o: ../components/display/font_mono.c
	$(CC) -O2 -std=gnu11 $(SIM_I) -c $< -o $@
scanner_sim: $(SIM_CPP) $(SIM_O) $(wildcard $(MAIN)/*.h) $(wildcard $(LTE)/*.h)
	$(CXX) $(CXXFLAGS) -Wno-return-type -Wno-sign-compare $(SIM_I) $(SIM_CPP) $(SIM_O) -o $@

# The looser limits the scanner uses.
eager_test: eager_test.cpp $(LTE)/lte.cpp $(LTE)/lte.h $(LTE)/lte_tables.h
	$(CXX) $(CXXFLAGS) -I$(LTE) eager_test.cpp $(LTE)/lte.cpp -o $@

# 3. The same dump from the reference (original tables, built at start-up) and the scanner build.
dump_ref: compare_dump.cpp $(REF)/lte.cpp $(REF)/lte.h
	$(CXX) $(CXXFLAGS) -I$(REF) compare_dump.cpp $(REF)/lte.cpp -o $@

dump_new: compare_dump.cpp $(LTE)/lte.cpp $(LTE)/lte.h $(LTE)/lte_tables.h
	$(CXX) $(CXXFLAGS) -I$(LTE) compare_dump.cpp $(LTE)/lte.cpp -o $@

test: lte_test network_cells network_test nr_test starlink_test phones_test tuned_test scanner_sim eager_test dump_ref dump_new towerlog_test towerlog_gen busy_test
	./lte_test
	./network_cells
	./network_test
	./nr_test
	./starlink_test
	./phones_test
	./tuned_test
	./scanner_sim > sim.txt || { tail -60 sim.txt; exit 1; }
	python3 ../tools/tower_log.py sim_log.bin -o sim.csv
	grep -q "505-01 Telstra, area 19753, tower 819061, sector 39" sim.csv
	python3 ../tools/tower_log.py sim_log.bin --sky -o sim_sky.txt
	grep -q "sky: 2622.5 MHz cell 77, shift" sim_sky.txt
	./eager_test
	./dump_ref > ref.txt
	./dump_new > new.txt
	python3 compare_outputs.py ref.txt new.txt
	./towerlog_test
	./busy_test
	python3 tower_log_roundtrip.py ./towerlog_gen .

clean:
	rm -f lte_test network_cells network_test nr_test starlink_test phones_test tuned_test eager_test dump_ref dump_new ref.txt new.txt towerlog_test towerlog_gen busy_test spectrum.o \
	  ring.bin expected.txt out.csv
