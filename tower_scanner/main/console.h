// USB Serial/JTAG console: log lines that never block, and single-key input (u, d, o).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
void console_init(void);
void console_logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int console_getc(void);   // -1 when no key is waiting
// Writes n bytes, waiting up to timeout_ms in all for the USB buffer. False if they did not all go.
bool console_write_wait(const char *text, size_t n, unsigned timeout_ms);
#ifdef __cplusplus
}
#endif
