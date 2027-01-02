/* ST7789 driver for the scanner. GPL-3.0 as the rest of the project.
 *
 * The panel initialisation sequence, pins, colour inversion and backlight are taken from
 * components/bsp/src/bsp_display.c of passport-os (MIT licence):
 *
 *   Copyright (c) 2026 FoloToy. MIT License (the passport-os LICENSE file), which permits use,
 *   copying, modification and redistribution of that code with the notice kept, as required by
 *   the MIT terms.
 *
 * The vendor sequence (porch, power, gamma) is the panel vendor's reference values; a different
 * panel needs its own. No LVGL: text and bars are drawn through a small strip buffer. */
#include "display.h"
#include <string.h>
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "font.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Pins and panel parameters: bsp_pins.h of passport-os. */
#define LCD_SPI_HOST SPI2_HOST
#define LCD_MOSI     9
#define LCD_SCLK     8
#define LCD_CS       1
#define LCD_DC       20
#define LCD_RST      (-1)          /* not wired to the MCU: software reset */
#define LCD_BL       21
#define LCD_PCLK_HZ  (40 * 1000 * 1000)
#define LCD_INVERT   1             /* this panel needs inversion (INVON) */
#define BL_TIMER     LEDC_TIMER_0
#define BL_MODE      LEDC_LOW_SPEED_MODE
#define BL_CHANNEL   LEDC_CHANNEL_0
#define BL_RES       LEDC_TIMER_10_BIT
#define BL_FREQ_HZ   20000

#define STRIP_ROWS 32              /* the tallest text line */

static esp_lcd_panel_handle_t panel;
static esp_lcd_panel_io_handle_t io;
static uint16_t *strip;            /* DMA-capable, big-endian RGB565 */
static bool backlight_ready;

typedef struct {
  uint8_t cmd;
  uint8_t data[16];
  uint8_t len;
  uint16_t delay_ms;
} init_cmd_t;

/* From bsp_display.c ST7789P3_CMDS (MIT). */
static const init_cmd_t ST7789_CMDS[] = {
    {0xB2, {0x05, 0x05, 0x00, 0x33, 0x33}, 5, 0},
    {0xB7, {0x35}, 1, 0},
    {0xBB, {0x21}, 1, 0},
    {0xC0, {0x2C}, 1, 0},
    {0xC2, {0x01}, 1, 0},
    {0xC3, {0x0B}, 1, 0},
    {0xC4, {0x20}, 1, 0},
    {0xC6, {0x0F}, 1, 0},
    {0xD0, {0xA7, 0xA1}, 2, 0},
    {0xD0, {0xA4, 0xA1}, 2, 0},
    {0xD6, {0xA1}, 1, 0},
    {0xE0, {0xD0, 0x04, 0x08, 0x0A, 0x09, 0x05, 0x2D, 0x43, 0x49, 0x09, 0x16, 0x15, 0x26, 0x2B}, 14, 0},
    {0xE1, {0xD0, 0x03, 0x09, 0x0A, 0x0A, 0x06, 0x2E, 0x44, 0x40, 0x3A, 0x15, 0x15, 0x26, 0x2A}, 14, 10},
};

static void backlight_init(void) {
  ledc_timer_config_t timer = {
      .speed_mode = BL_MODE, .timer_num = BL_TIMER, .duty_resolution = BL_RES,
      .freq_hz = BL_FREQ_HZ, .clk_cfg = LEDC_USE_XTAL_CLK,
  };
  ledc_channel_config_t channel = {
      .gpio_num = LCD_BL, .speed_mode = BL_MODE, .channel = BL_CHANNEL, .timer_sel = BL_TIMER,
      .duty = 0, .hpoint = 0,
  };
  if (ledc_timer_config(&timer) == ESP_OK && ledc_channel_config(&channel) == ESP_OK) backlight_ready = true;
}

void display_backlight(bool on) {
  if (!backlight_ready) return;
  ledc_set_duty(BL_MODE, BL_CHANNEL, on ? (1u << 10) - 1u - 200u : 0);   /* about 80% */
  ledc_update_duty(BL_MODE, BL_CHANNEL);
}

bool display_init(void) {
  if (panel) return true;
  spi_bus_config_t bus = {
      .mosi_io_num = LCD_MOSI, .sclk_io_num = LCD_SCLK, .miso_io_num = -1, .quadwp_io_num = -1,
      .quadhd_io_num = -1, .max_transfer_sz = DISPLAY_W * STRIP_ROWS * 2,
  };
  if (spi_bus_initialize(LCD_SPI_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK) return false;
  esp_lcd_panel_io_spi_config_t io_cfg = {
      .cs_gpio_num = LCD_CS, .dc_gpio_num = LCD_DC, .pclk_hz = LCD_PCLK_HZ, .spi_mode = 0,
      .lcd_cmd_bits = 8, .lcd_param_bits = 8, .trans_queue_depth = 4,
  };
  if (esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_SPI_HOST, &io_cfg, &io) != ESP_OK) return false;
  esp_lcd_panel_dev_config_t dev = {
      .reset_gpio_num = LCD_RST, .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB, .bits_per_pixel = 16,
  };
  if (esp_lcd_new_panel_st7789(io, &dev, &panel) != ESP_OK) return false;
  esp_lcd_panel_reset(panel);
  esp_lcd_panel_init(panel);
  for (size_t i = 0; i < sizeof ST7789_CMDS / sizeof ST7789_CMDS[0]; i++) {
    const init_cmd_t *c = &ST7789_CMDS[i];
    esp_lcd_panel_io_tx_param(io, c->cmd, c->data, c->len);
    if (c->delay_ms) vTaskDelay(pdMS_TO_TICKS(c->delay_ms));
  }
  esp_lcd_panel_invert_color(panel, LCD_INVERT);
  esp_lcd_panel_mirror(panel, false, false);
  esp_lcd_panel_set_gap(panel, 0, 0);
  esp_lcd_panel_disp_on_off(panel, true);
  strip = heap_caps_malloc(DISPLAY_W * STRIP_ROWS * sizeof(uint16_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  if (!strip) return false;
  backlight_init();
  display_fill_rect(0, 0, DISPLAY_W, DISPLAY_H, 0x0000);
  display_backlight(true);
  return true;
}

static uint16_t be(uint16_t colour) { return (uint16_t)((colour >> 8) | (colour << 8)); }

/* Sends rows y0..y0+h-1 from strip (already big-endian). Waits until the transfer is done. */
static void send(int x, int y, int w, int h, const uint16_t *pixels) {
  esp_lcd_panel_draw_bitmap(panel, x, y, x + w, y + h, pixels);
  /* A NOP queued behind the bitmap: returns only once the bitmap has left the bus. */
  esp_lcd_panel_io_tx_param(io, 0x00, NULL, 0);
}

void display_fill_rect(int x, int y, int w, int h, uint16_t colour) {
  if (!panel || !strip || w <= 0 || h <= 0) return;
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > DISPLAY_W) w = DISPLAY_W - x;
  if (y + h > DISPLAY_H) h = DISPLAY_H - y;
  if (w <= 0 || h <= 0) return;
  uint16_t c = be(colour);
  for (int i = 0; i < w * (h < STRIP_ROWS ? h : STRIP_ROWS); i++) strip[i] = c;
  for (int row = 0; row < h; row += STRIP_ROWS) {
    int rows = h - row < STRIP_ROWS ? h - row : STRIP_ROWS;
    send(x, y + row, w, rows, strip);
  }
}

int display_char_width(display_font_t font) { return font == DISPLAY_FONT_BIG ? FONT_BIG_W : FONT_SMALL_W; }
int display_char_height(display_font_t font) { return font == DISPLAY_FONT_BIG ? FONT_BIG_H : FONT_SMALL_H; }

int display_text(int x, int y, const char *text, display_font_t font, uint16_t fg, uint16_t bg) {
  if (!panel || !strip || !text) return x;
  const int cw = display_char_width(font), ch = display_char_height(font);
  int chars = (int)strlen(text);
  if (x + chars * cw > DISPLAY_W) chars = (DISPLAY_W - x) / cw;
  if (chars <= 0 || y < 0 || y + ch > DISPLAY_H) return x;
  const int w = chars * cw;
  uint16_t f = be(fg), b = be(bg);
  /* One strip per text line: the rows of all its glyphs, already laid out. */
  for (int row = 0; row < ch; row++) {
    for (int i = 0; i < chars; i++) {
      unsigned code = (unsigned char)text[i];
      int g = (code >= 32 && code <= 126) ? (int)code - 32 : '?' - 32;
      for (int col = 0; col < cw; col++) {
        bool on = font == DISPLAY_FONT_BIG ? (FONT_BIG[g][row] >> (cw - 1 - col)) & 1
                                           : (FONT_SMALL[g][row] >> (cw - 1 - col)) & 1;
        strip[row * w + i * cw + col] = on ? f : b;
      }
    }
  }
  send(x, y, w, ch, strip);
  return x + w;
}
