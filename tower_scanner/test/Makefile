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

# 2. The recorded cells (network_samples.bin) against the scanner's lte.cpp.
network_cells: network_cells.cpp $(LTE)/lte.cpp $(LTE)/lte.h $(LTE)/lte_tables.h
	$(CXX) $(CXXFLAGS) -I$(LTE) network_cells.cpp $(LTE)/lte.cpp -o $@

# The looser limits the scanner uses.
eager_test: eager_test.cpp $(LTE)/lte.cpp $(LTE)/lte.h $(LTE)/lte_tables.h
	$(CXX) $(CXXFLAGS) -I$(LTE) eager_test.cpp $(LTE)/lte.cpp -o $@

# 3. The same dump from the reference (original tables, built at start-up) and the scanner build.
dump_ref: compare_dump.cpp $(REF)/lte.cpp $(REF)/lte.h
	$(CXX) $(CXXFLAGS) -I$(REF) compare_dump.cpp $(REF)/lte.cpp -o $@

dump_new: compare_dump.cpp $(LTE)/lte.cpp $(LTE)/lte.h $(LTE)/lte_tables.h
	$(CXX) $(CXXFLAGS) -I$(LTE) compare_dump.cpp $(LTE)/lte.cpp -o $@

test: lte_test network_cells eager_test dump_ref dump_new towerlog_test towerlog_gen busy_test
	./lte_test
	./network_cells
	./eager_test
	./dump_ref > ref.txt
	./dump_new > new.txt
	python3 compare_outputs.py ref.txt new.txt
	./towerlog_test
	./busy_test
	python3 tower_log_roundtrip.py ./towerlog_gen .

clean:
	rm -f lte_test network_cells eager_test dump_ref dump_new ref.txt new.txt towerlog_test towerlog_gen busy_test spectrum.o \
	  ring.bin expected.txt out.csv
