# LTE cell finder (GPL-3.0), from tower-compare firmware/src/lte.cpp. See lte.cpp for changes.
idf_component_register(SRCS "lte.cpp" INCLUDE_DIRS "." REQUIRES esp_hw_support)
