// Finds 5G cells in a snapshot, from their synchronisation signals (3GPP TS 38.211, 7.4.2). That
// gives the physical cell ID, 0 to 1007, and nothing about whose cell it is.
//
// A tower sends the pair only every 20 ms as a rule, so about one snapshot in 25 catches it, and
// it need not be in the middle of the channel: it is looked for at every place the standard
// allows. Bands 1, 3 and 7, where its subcarriers are 15 kHz apart.
//
// Derived from tower-compare (GPL-3.0), firmware/src/nr.h.
#pragma once
#include <stdint.h>
#include "lte.h"

struct NrCell {
  int id;                                   // physical cell ID
  int khz;                                  // where its sync signals are
  float dbfs;                               // their power
  float snr;                                // dB over noise and other towers together
  float offsetHz;                           // carrier offset from where it was looked for
  float at;                                 // when its PSS starts, in us into the snapshot
};

// False if there is no memory for its tables. Call after lteBegin().
bool nrBegin();

// Looks at every allowed place from fromKhz to toKhz that lies within 6.8 MHz of the tuned frequency.
// The crystal must be known already, from an LTE cell: errorPpm. Returns how many cells, up to max.
// stop() is asked before each place; when it returns true the search ends early. Overwrites the scratch
// bank only.
int nrFind(const uint32_t *samples, unsigned tunedMhz, int fromKhz, int toKhz, float errorPpm, NrCell *found, int max,
           bool (*stop)(void *) = nullptr, void *context = nullptr);
