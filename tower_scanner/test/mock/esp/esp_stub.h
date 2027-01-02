// Just enough of ESP-IDF to run the scanner's loop on a computer (scanner_sim.cpp).
#pragma once
#include <stddef.h>
#include <stdint.h>
#define MALLOC_CAP_8BIT 0
#define pdMS_TO_TICKS(ms) (ms)
#ifdef __cplusplus
extern "C" {
#endif
int64_t esp_timer_get_time(void);
void esp_restart(void);
size_t heap_caps_get_free_size(int);
size_t heap_caps_get_minimum_free_size(int);
void vTaskDelay(unsigned ticks);
#ifdef __cplusplus
}
#endif
