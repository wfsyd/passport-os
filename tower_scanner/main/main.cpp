// Towers: receive-only LTE cell and carrier strength scanner for the ESP32-C3 badge.
// GPL-3.0. See README.md.
#include <cstdio>
#include "lte.h"
extern "C" {
#include "buttons.h"
#include "console.h"
#include "display.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "receiver.h"
#include "scan.h"
#include "ui.h"
}

namespace {

// Starting point: the Syd/Melb centre the scanner starts on.
const unsigned START_MHZ = 2140;

// Radio did not start, or memory was short: only the keys work, and the idle timer.
void stop_here(const char *line1, const char *line2) {
  ui_message(line1, line2);
  console_logf("STOP %s %s", line1, line2);
  int64_t since = esp_timer_get_time();
  for (;;) {
    button_t b = buttons_poll();
    int c = console_getc();
    if (b == BUTTON_OK || c == 'o' || c == 'O' || esp_timer_get_time() - since > 600LL * 1000000LL) esp_restart();
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

}  // namespace

extern "C" void app_main(void) {
  // First action: blank the OTA data, so any reset (crash, power cut, restart) boots passport-os.
  const esp_partition_t *otadata =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, "otadata");
  for (int i = 0; otadata && i < 3 && esp_partition_erase_range(otadata, 0, otadata->size) != ESP_OK; i++) {}

  esp_log_level_set("*", ESP_LOG_NONE);
  console_init();
  bool keys = buttons_init();
  bool screen = display_init();
  ui_message("Towers", "starting");
  if (!keys) console_logf("WARN buttons not available: use the console keys u, d, o");
  if (!screen) console_logf("WARN screen not available");

  if (!lteBegin()) stop_here("Memory", "short");
  if (!receiver_start(START_MHZ)) stop_here("Radio", "not started");
  if (!scan_init()) stop_here("Memory", "short");

  console_logf("START towers, city %s", scan_city());
  scan_run();   // does not return: it restarts into passport-os
}
