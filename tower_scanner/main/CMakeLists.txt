# The scanner's application: loop, strength and cell logic, screen pages (GPL-3.0).
idf_component_register(
    SRCS "main.cpp" "scan.cpp" "scan_modes.cpp" "phones.cpp" "ui.cpp" "console.c" "spectrum.c" "busy.c" "towerlog.c" "towerlog_flash.c"
    INCLUDE_DIRS "."
    REQUIRES receiver lte display buttons esp_partition esp_system esp_timer driver esp_adc esp_driver_usb_serial_jtag freertos)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
