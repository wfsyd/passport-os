# Button polling (GPL-3.0). Voltage windows from passport-os bsp (MIT), see buttons.c.
idf_component_register(SRCS "buttons.c" INCLUDE_DIRS "." REQUIRES esp_adc esp_timer)
