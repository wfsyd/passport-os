// Reads which network a cell belongs to: the first part of its "system information block 1"
// (3GPP TS 36.331), which towers send to every phone in the sixth millisecond of every other
// 10 ms frame. That gives the network codes, the area code and the cell's full number.
//
// It needs a snapshot holding that whole millisecond, and a cell whose width, ports and frame
// number are known (lte.h). Channels of 3 MHz and up, FDD.
//
// Derived from tower-compare (GPL-3.0), firmware/src/network.h.
#pragma once
#include "lte.h"

struct NetworkInfo {
  int count;                                // networks sharing the cell; 0 if not read
  struct { int country, network, digits; } code[6];   // 505 and 1, with 2 digits, is 505-01
  int area;                                 // tracking area
  uint32_t cell;                            // 28 bits: for most, the tower and then 8 bits of sector
};

// Where in a snapshot the cell's PSS should be found (LteCell::at) for this to work, in us.
static const int NETWORK_AT = 441;

enum NetworkResult { NETWORK_NOTHING, NETWORK_HALF, NETWORK_READ };   // half: the pointer to it, but not the message

// False if there is no memory for its tables.
bool networkBegin();

// The cell must have been found in these same samples, with its info filled in from before.
// What is heard of a message is kept, and added to the next try for the same cell.
// The samples are overwritten: they are the largest part of the memory this needs.
NetworkResult networkRead(uint32_t *samples, float offsetHz, const LteCell &cell, NetworkInfo *info);
