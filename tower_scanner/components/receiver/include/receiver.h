/* Receive-only raw I/Q snapshots on the ESP32-C3 (GPL-3.0).
 * Reduced from ESP-SDR main/targets/esp32c3/receiver.c (https://github.com/ESPARGOS/esp-sdr),
 * commit 1e8715f. The capture path (registers, reserved bank, critical section, tuning) is
 * the same, but the wait for a set time is now part of it. Not safe to call from two tasks. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

#define RECEIVER_MAX_SAMPLES 16380u /* one snapshot at 16 MS/s is about 1.02 ms */

/* Starts the Wi-Fi PHY (never NVS), tunes to mhz. False if the radio did not come up. */
bool receiver_start(unsigned mhz);

/* Takes effect at the next capture. Returns false outside 100..6000 MHz. */
bool receiver_tune(unsigned mhz);

/* Hardware AGC (default), or a fixed PHY gain index up to receiver_gain_max(). */
void receiver_gain_auto(void);
void receiver_gain_manual(unsigned index);
unsigned receiver_gain_max(void);

typedef enum { RECEIVER_16_MSPS, RECEIVER_40_MSPS } receiver_rate_t;

/* Settles on the tuned frequency now (a few ms after a retune) and not at the next capture. Call it
 * before working out a time for receiver_capture_at. */
void receiver_prepare(void);

/* Captures n samples at 16 MS/s and stops. NULL on failure. The samples stay valid until the
 * next capture: bits 0-9 are Q and 10-19 are I (both signed). The caller must stop SPI traffic
 * to the display first. */
const uint32_t *receiver_capture(unsigned n);

/* The same at either rate, starting at esp_timer time when (waited for, if it is less than 20 ms
 * away). Filling the buffer first takes up to 1 ms. *at is set to when the capture started. */
const uint32_t *receiver_capture_at(unsigned n, receiver_rate_t rate, int64_t when, int64_t *at);

static inline int receiver_q(uint32_t w) { return (int32_t)(w << 22) >> 22; }
static inline int receiver_i(uint32_t w) { return (int32_t)(w << 12) >> 22; }

#ifdef __cplusplus
}
#endif
