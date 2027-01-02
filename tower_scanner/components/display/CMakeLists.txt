# ST7789 panel driver and bitmap fonts. GPL-3.0. Panel settings from passport-os (MIT), see display.c.
idf_component_register(SRCS "display.c" "font_mono.c" INCLUDE_DIRS "."
    PRIV_REQUIRES esp_driver_gpio esp_driver_spi esp_driver_ledc esp_lcd esp_timer esp_hw_support driver)
