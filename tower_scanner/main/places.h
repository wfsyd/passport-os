// Who sends on what: tower-to-phone frequencies by city, from ACMA's licence register of
// 24 December 2026: both who holds each block, and what towers within 20 km are registered to send.
// Only blocks this radio can tune to, so Telstra's band 3 is missing or cut short in every city.
// Vodafone includes TPG, its parent.
//
// Licences go by city, not state: outside the capitals the blocks differ. The carriers' centres
// are given only where they were seen on the air, in Hobart, except for Telstra's 2659.8 MHz.
//
// 2620-2630 is Telstra's everywhere (held by Delta Networks, at its address), but only Sydney,
// Melbourne and Brisbane have towers on it, so it is left out elsewhere. Starlink's phone service
// uses the same block.
#pragma once

enum Carrier { TELSTRA, OPTUS, VODAFONE, CARRIERS };
static const char *const CARRIER_NAMES[CARRIERS] = {"Telstra", "Optus", "Vodafone"};

struct Block {
  Carrier carrier;
  int band;
  int from, to;                                              // MHz; none wider than 25
  int khz;                                                   // the LTE carrier's centre, where known
};
struct Place { const char *name; const Block *blocks; int count; };

// 1840-1850 is Vodafone's by licence, in two 5 MHz halves, and is sent as one 10 MHz carrier.
static const Block HOBART[] = {
  {TELSTRA, 3, 1825, 1840, 0}, {VODAFONE, 3, 1840, 1850, 1845000}, {VODAFONE, 3, 1850, 1860, 0}, {OPTUS, 3, 1860, 1880, 1870000},
  {TELSTRA, 1, 2110, 2130, 2120000}, {OPTUS, 1, 2130, 2150, 2139900}, {VODAFONE, 1, 2150, 2170, 2160000},
  {TELSTRA, 7, 2630, 2650, 0}, {TELSTRA, 7, 2650, 2670, 2659800}, {OPTUS, 7, 2670, 2690, 2680000},
};
static const Block SYDNEY_MELBOURNE[] = {
  {TELSTRA, 3, 1805, 1820, 0},
  {VODAFONE, 3, 1820, 1835, 0}, {VODAFONE, 3, 1835, 1850, 0}, {OPTUS, 3, 1850, 1865, 0},
  {VODAFONE, 1, 2110, 2125, 0}, {TELSTRA, 1, 2125, 2130, 0}, {OPTUS, 1, 2130, 2150, 0},
  {TELSTRA, 1, 2150, 2160, 0}, {VODAFONE, 1, 2160, 2170, 0},
  {TELSTRA, 7, 2620, 2630, 0}, {TELSTRA, 7, 2630, 2650, 0}, {TELSTRA, 7, 2650, 2670, 2659800}, {OPTUS, 7, 2670, 2690, 0},
};
static const Block BRISBANE[] = {
  {VODAFONE, 3, 1825, 1850, 0}, {OPTUS, 3, 1850, 1865, 0},
  {TELSTRA, 1, 2110, 2130, 0}, {OPTUS, 1, 2130, 2150, 0}, {VODAFONE, 1, 2150, 2170, 0},
  {TELSTRA, 7, 2620, 2630, 0}, {TELSTRA, 7, 2630, 2650, 0}, {TELSTRA, 7, 2650, 2670, 2659800}, {OPTUS, 7, 2670, 2690, 0},
};
static const Block PERTH[] = {
  {VODAFONE, 3, 1825, 1850, 0}, {OPTUS, 3, 1850, 1865, 0},
  {TELSTRA, 1, 2110, 2130, 0}, {OPTUS, 1, 2130, 2150, 0}, {VODAFONE, 1, 2150, 2170, 0},
  {TELSTRA, 7, 2630, 2650, 0}, {TELSTRA, 7, 2650, 2670, 2659800}, {OPTUS, 7, 2670, 2690, 0},
};
static const Block ADELAIDE[] = {
  {VODAFONE, 3, 1825, 1850, 0}, {OPTUS, 3, 1850, 1865, 0}, {VODAFONE, 3, 1865, 1870, 0},
  {TELSTRA, 1, 2110, 2130, 0}, {OPTUS, 1, 2130, 2150, 0}, {VODAFONE, 1, 2150, 2170, 0},
  {TELSTRA, 7, 2630, 2650, 0}, {TELSTRA, 7, 2650, 2670, 2659800}, {OPTUS, 7, 2670, 2690, 0},
};
static const Block CANBERRA[] = {
  {VODAFONE, 3, 1825, 1830, 0}, {VODAFONE, 3, 1830, 1845, 0}, {VODAFONE, 3, 1845, 1855, 0}, {OPTUS, 3, 1855, 1875, 0},
  {VODAFONE, 3, 1875, 1880, 0},
  {TELSTRA, 1, 2110, 2130, 0}, {OPTUS, 1, 2130, 2150, 0}, {TELSTRA, 1, 2150, 2160, 0}, {VODAFONE, 1, 2160, 2170, 0},
  {TELSTRA, 7, 2630, 2650, 0}, {TELSTRA, 7, 2650, 2670, 2659800}, {OPTUS, 7, 2670, 2690, 0},
};
static const Block DARWIN[] = {
  {TELSTRA, 3, 1825, 1840, 0}, {VODAFONE, 3, 1840, 1845, 0}, {OPTUS, 3, 1845, 1870, 0}, {VODAFONE, 3, 1870, 1880, 0},
  {TELSTRA, 1, 2110, 2130, 0}, {OPTUS, 1, 2130, 2150, 0}, {VODAFONE, 1, 2150, 2170, 0},
  {TELSTRA, 7, 2630, 2650, 0}, {TELSTRA, 7, 2650, 2670, 2659800}, {OPTUS, 7, 2670, 2690, 0},
};
static const Place PLACES[] = {
  {"Hobart", HOBART, sizeof HOBART / sizeof HOBART[0]},
  {"Syd/Melb", SYDNEY_MELBOURNE, sizeof SYDNEY_MELBOURNE / sizeof SYDNEY_MELBOURNE[0]},
  {"Brisbane", BRISBANE, sizeof BRISBANE / sizeof BRISBANE[0]},
  {"Perth", PERTH, sizeof PERTH / sizeof PERTH[0]},
  {"Adelaide", ADELAIDE, sizeof ADELAIDE / sizeof ADELAIDE[0]},
  {"Canberra", CANBERRA, sizeof CANBERRA / sizeof CANBERRA[0]},
  {"Darwin", DARWIN, sizeof DARWIN / sizeof DARWIN[0]},
};
static const int PLACE_COUNT = sizeof PLACES / sizeof PLACES[0];
