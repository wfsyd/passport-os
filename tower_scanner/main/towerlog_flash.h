// The towerlog partition for the ring. GPL-3.0.
#pragma once
#include <stdbool.h>
#include "towerlog.h"
#ifdef __cplusplus
extern "C" {
#endif
// Finds the "towerlog" partition and opens the ring on it. False if missing or unreadable.
// The ring's io functions hold the partition handle, which is looked up again by name.
bool towerlog_flash_open(towerlog_t *l);
#ifdef __cplusplus
}
#endif
