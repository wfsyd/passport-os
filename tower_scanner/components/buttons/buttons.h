// Three buttons on one ADC pin, read by polling (ADC oneshot with calibration).
// Thresholds from components/bsp/include/bsp_pins.h of passport-os (MIT).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef enum { BUTTON_NONE, BUTTON_UP, BUTTON_DOWN, BUTTON_OK } button_t;

bool buttons_init(void);
// Millivolts on the button pin, or -1 if unavailable.
int buttons_read_mv(void);
// Returns a press once, after it is debounced. A button already held at start is ignored until
// it is released. Cheap enough to call often (one ADC read).
button_t buttons_poll(void);

#ifdef __cplusplus
}
#endif
