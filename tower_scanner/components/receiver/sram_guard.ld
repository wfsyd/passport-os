/* From ESP-SDR main/targets/esp32c3/sram_guard.ld (GPL-3.0). The C3 RF capture bank is
 * 0x3fca0000-0x3fcc0000: scratch 0x3fca0000-0x3fcb0000 and samples 0x3fcb0000-0x3fcc0000. */
ASSERT(_iram_end <= 0x403a0000, "C3 RF dump overlaps IRAM")
ASSERT(_data_end <= 0x3fca0000, "C3 RF dump overlaps data")
ASSERT(_bss_end <= 0x3fca0000, "C3 RF dump overlaps BSS")
