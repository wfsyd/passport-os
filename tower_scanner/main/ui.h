// The screen pages (scan_page_t). Drawn between captures only (the SPI bus is quiet then).
#pragma once
#include "scan.h"
#ifdef __cplusplus
extern "C" {
#endif
void ui_redraw(void);
void ui_message(const char *line1, const char *line2);
// Steps to the next page (+1) or the one before (-1), round and round.
void ui_step_page(int by);
scan_page_t ui_page(void);
#ifdef __cplusplus
}
#endif
