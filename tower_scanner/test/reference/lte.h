// Finds LTE cells in a snapshot from the signals every tower broadcasts so phones can lock on:
// the primary and secondary synchronisation signals (3GPP TS 36.211, 6.11). Together they
// carry the physical cell ID, 0 to 503. Every other pair opens a 10 ms frame and is followed by
// a short broadcast, which gives the channel's width and the number of antenna ports.
//
// The pair is sent every 5 ms and a snapshot lasts 1 ms, so about one in six catches it.
#pragma once
#include <stdint.h>

static const int LTE_SAMPLES = 16380;       // a full snapshot at 16 MS/s

struct LteInfo {
  float mhz;                                // channel width; 0 if the broadcast was not read
  int ports;                                // antenna ports: 1, 2 or 4
  int frame;                                // the tower's frame counter, 0 to 1023
  int spare;                                // 10 bits kept for later use, normally 0
  int phich;                                // 3 bits: room taken by acknowledgements, for network.h
};

struct LteCell {
  int id;                                   // physical cell ID
  float dbfs;                               // sync signal power
  float quality;                            // 0 to 1: how much of what was received is this cell
  float snr;                                // dB over noise and other towers together
  float offsetHz;                           // carrier offset from where it was looked for
  float at;                                 // when its PSS starts, in us into the snapshot
  bool second;                              // the PSS is the one mid-frame, with no broadcast
  LteInfo info;
};

// False if there is no memory for its tables.
bool lteBegin();

// Looks for cells on a carrier centred offsetHz from the tuned frequency (up to about 6 MHz).
// The crystal is off by some parts per million: errorHz is where to look, and withinHz how far
// to either side. Returns how many of the 3 sync groups held a cell, strongest first.
int lteFind(const uint32_t *samples, float offsetHz, float errorHz, float withinHz, LteCell found[3]);
