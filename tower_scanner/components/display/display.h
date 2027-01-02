// ST7789 240x320 panel through esp_lcd, drawn a strip at a time (no full framebuffer, no LVGL).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef enum { DISPLAY_FONT_SMALL, DISPLAY_FONT_BIG } display_font_t;

// Colours are RGB565 (0xRRRR RGGG GGGB BBBB) in host order.
#define DISPLAY_W 240
#define DISPLAY_H 320

bool display_init(void);
void display_fill_rect(int x, int y, int w, int h, uint16_t colour);
// Draws text with its cell background. Returns the x just after the text.
int display_text(int x, int y, const char *text, display_font_t font, uint16_t fg, uint16_t bg);
// Pixels per character cell for a font.
int display_char_width(display_font_t font);
int display_char_height(display_font_t font);
void display_backlight(bool on);

#ifdef __cplusplus
}
#endif
