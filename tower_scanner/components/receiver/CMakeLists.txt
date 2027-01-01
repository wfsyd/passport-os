# Receive-only snapshot engine for the ESP32-C3. GPL-3.0 (see LICENSE in the project root).
idf_component_register(
    SRCS "receiver.c" "rx_recalibration.c" "rx_calibration_state.c" "rx_gain_verify.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    PRIV_REQUIRES esp_phy esp_wifi esp_event esp_timer esp_hw_support heap)

# Fail the link if static data or code reaches the capture bank (0x3fca0000 and up).
target_link_options(${COMPONENT_LIB} INTERFACE "-T${CMAKE_CURRENT_LIST_DIR}/sram_guard.ld")

# PHY hooks from ESP-SDR's C3 build (the pinned PHY archives; see the README).
target_link_options(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=chip_v7_set_chan_ana"
    "-Wl,--wrap=set_rx_gain_cal_dc"
    "-Wl,--wrap=set_rx_gain_table")
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
