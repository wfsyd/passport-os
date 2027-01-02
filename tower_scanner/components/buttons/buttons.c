/* Three buttons on ADC1 channel 0 (GPIO0), polled. GPL-3.0.
 * Copyright (c) 2026 FoloToy (passport-os), MIT License: the window table is from its bsp.
 * Voltage windows and the ADC setup (12 dB attenuation, curve-fitting calibration) follow
 * components/bsp/src/bsp_button.c and bsp_pins.h of passport-os (MIT licence). */
#include "buttons.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_timer.h"
#include "hal/adc_types.h"

#define BTN_ADC_UNIT    ADC_UNIT_1
#define BTN_ADC_CHANNEL ADC_CHANNEL_0    /* GPIO0 */
#define BTN_ATTEN       ADC_ATTEN_DB_12
#define DEBOUNCE_US     15000
#define DEBOUNCE_READS  4     /* polls can be far apart during decoding: time alone is not enough */

/* {min_mV, max_mV} per key, in the order UP, DOWN, OK: bsp_pins.h BSP_BTN_MV_TABLE. */
static const uint16_t BTN_MV[3][2] = {{0, 150}, {150, 450}, {450, 1000}};

static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t cali;
static button_t stable = BUTTON_NONE, candidate = BUTTON_NONE;
static int64_t candidate_since;
static int candidate_reads;
static bool armed, reported;

int buttons_read_mv(void) {
  if (!adc || !cali) return -1;
  int raw = 0, mv = 0;
  if (adc_oneshot_read(adc, BTN_ADC_CHANNEL, &raw) != ESP_OK) return -1;
  if (adc_cali_raw_to_voltage(cali, raw, &mv) != ESP_OK) return -1;
  return mv;
}

static button_t classify(int mv) {
  if (mv < 0 || mv >= 2500) return BUTTON_NONE;       /* released: pulled up to 3.3 V */
  for (int i = 0; i < 3; i++)
    if (mv >= BTN_MV[i][0] && mv < BTN_MV[i][1]) return (button_t)(BUTTON_UP + i);
  return BUTTON_NONE;                                 /* between windows: not a press */
}

bool buttons_init(void) {
  const adc_oneshot_unit_init_cfg_t unit = {.unit_id = BTN_ADC_UNIT};
  if (adc_oneshot_new_unit(&unit, &adc) != ESP_OK) return false;
  const adc_oneshot_chan_cfg_t chan = {.atten = BTN_ATTEN, .bitwidth = ADC_BITWIDTH_DEFAULT};
  if (adc_oneshot_config_channel(adc, BTN_ADC_CHANNEL, &chan) != ESP_OK) return false;
  const adc_cali_curve_fitting_config_t cal = {
      .unit_id = BTN_ADC_UNIT, .chan = BTN_ADC_CHANNEL, .atten = BTN_ATTEN, .bitwidth = ADC_BITWIDTH_DEFAULT,
  };
  if (adc_cali_create_scheme_curve_fitting(&cal, &cali) != ESP_OK) return false;
  /* Armed once a released reading is seen, so a button held since boot does nothing. */
  armed = false;
  return true;
}

button_t buttons_poll(void) {
  int64_t now = esp_timer_get_time();
  button_t key = classify(buttons_read_mv());
  if (key != candidate) {
    candidate = key;
    candidate_since = now;
    candidate_reads = 1;
  } else if (++candidate_reads >= DEBOUNCE_READS && key != stable && now - candidate_since >= DEBOUNCE_US) {
    stable = key;
    reported = false;
  }
  if (!armed) {
    if (stable == BUTTON_NONE) armed = true;
    return BUTTON_NONE;
  }
  if (stable != BUTTON_NONE && !reported) {
    reported = true;
    return stable;
  }
  return BUTTON_NONE;
}
