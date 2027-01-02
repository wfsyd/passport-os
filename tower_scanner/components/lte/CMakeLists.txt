# LTE cell finder (GPL-3.0), from tower-compare firmware/src/lte.cpp. See lte.cpp for changes.
idf_component_register(SRCS "lte.cpp" "network.cpp" "nr.cpp" INCLUDE_DIRS "." REQUIRES esp_hw_support)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
