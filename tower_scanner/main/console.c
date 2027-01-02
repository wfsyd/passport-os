// GPL-3.0. Uses the USB Serial/JTAG driver directly with zero timeouts: with no PC attached the
// lines are dropped, never waited for.
#include "console.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "driver/usb_serial_jtag.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

void console_init(void) {
  if (usb_serial_jtag_is_driver_installed()) return;
  usb_serial_jtag_driver_config_t cfg = {.tx_buffer_size = 2048, .rx_buffer_size = 256};
  usb_serial_jtag_driver_install(&cfg);
}

void console_logf(const char *fmt, ...) {
  char line[200];
  va_list args;
  va_start(args, fmt);
  int n = vsnprintf(line, sizeof line - 1, fmt, args);
  va_end(args);
  if (n < 0) return;
  if (n > (int)sizeof line - 2) n = sizeof line - 2;
  line[n] = '\n';
  usb_serial_jtag_write_bytes(line, (size_t)n + 1, 0);
}

int console_getc(void) {
  uint8_t c = 0;
  return usb_serial_jtag_read_bytes(&c, 1, 0) == 1 ? c : -1;
}

bool console_write_wait(const char *text, size_t n, unsigned timeout_ms) {
  int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
  size_t done = 0;
  while (done < n) {
    if (esp_timer_get_time() >= deadline) return false;
    done += usb_serial_jtag_write_bytes(text + done, n - done, pdMS_TO_TICKS(10));
  }
  return true;
}
