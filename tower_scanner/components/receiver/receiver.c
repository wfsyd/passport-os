/* Receive-only snapshot engine for the ESP32-C3 (GPL-3.0).
 * Reduced from ESP-SDR main/targets/esp32c3/receiver.c (commit 1e8715f, GPL-3.0). The serial
 * command layer and CAPPHASE are dropped (CAPPHASE is off by default, so the trigger was never
 * delayed); the register sequence, reserved bank, critical section and tuning are as proven. */
#include "receiver.h"
#include <stdio.h>
#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "heap_memory_layout.h"
#include "soc/soc.h"
#include "rx_lo.h"
#include "rx_gain_force.h"
#include "rx_recalibration.h"

/* The capture engine writes to this 128 KiB bank; the upper 64 KiB receive the samples. The whole
 * bank is reserved from the heap. Static data and code must end below it (sram_guard.ld). */
SOC_RESERVE_MEMORY_REGION(0x3fca0000, 0x3fcc0000, c3_rf_dump);
#define IQ_WORDS       16380u
#define IQ_BUFFER      ((uint32_t *)0x3fcb0000)
#define UNWRITTEN      0xa5a0055au
#define SRAM_OWNER_REG 0x600c1020u
#define DUMP_CTRL_REG  0x60033d5cu
#define DUMP_LANE_REG  0x60033d90u
#define GAIN_REG       0x6001c02cu
#define DUMP_ENABLE    (1u << 31)
#define DUMP_RATE_16   (1u << 16) /* divides the 80 MS/s dump clock by five: 16 MS/s */
#define DUMP_RATE_40   (1u << 15) /* divides it by two: 40 MS/s */
#define DUMP_TRIGGER   (1u << 19)
#define DUMP_DONE      (1u << 18)
#define DUMP_TIMEOUT_US 20000

extern void stop_tx_tone(unsigned);
extern void rom_pbus_workmode(void);
extern void rom_pbus_xpd_rx_on(unsigned);
extern void rom_pbus_xpd_tx_off(void);
extern void rom_set_rxclk_en(unsigned);
extern void set_chanfreq(unsigned, unsigned);
extern void phy_set_freq(unsigned, int);
extern unsigned rom1_chip_i2c_readReg(unsigned, unsigned, unsigned);
extern void rom1_chip_i2c_writeReg(unsigned, unsigned, unsigned, unsigned);
extern bool rx_gain_verified_apply(bool manual, unsigned index);
extern bool rx_gain_verified_check(unsigned index);

static const char *TAG = "receiver";
static unsigned frequency_mhz = 2412;
static bool rx_ready, gain_manual, gain_applied = true;
static unsigned gain_code = 40;
static portMUX_TYPE capture_mux = portMUX_INITIALIZER_UNLOCKED;

#define FREQ_MIN 100u
#define FREQ_MAX 6000u

static void tune_rx(unsigned mhz) {
    static unsigned calibrated_mhz;
    if (calibrated_mhz != mhz || rx_recalibration_stale()) {
        rx_recalibrate(mhz);
        calibrated_mhz = mhz;
    }
    rx_lo_plan_t plan = rx_lo_plan(mhz);
    bool channel = (mhz >= 2412 && mhz <= 2472 && (mhz - 2412) % 5 == 0) || mhz == 2484;
    rx_lo_select(false);
    set_chanfreq(channel ? mhz : 2412, 0);
    if (!channel) phy_set_freq(plan.mhz, plan.offset_khz);
}

/* Maximum calibrated PHY gain index; never exposes uncalibrated slots. */
static unsigned gain_max_raw(void) {
    unsigned maximum = (REG_READ(GAIN_REG) >> 8) & 127u;
    return maximum < 80u ? maximum : 0u;
}

unsigned receiver_gain_max(void) { return gain_max_raw(); }

static void gain_apply(void) {
    if (gain_code > gain_max_raw()) gain_code = gain_max_raw();
    gain_applied = rx_gain_verified_apply(gain_manual, gain_code);
}

static void prepare_rx(void) {
    if (rx_ready && !rx_recalibration_stale()) {
        if (gain_manual) gain_applied = rx_gain_verified_check(gain_code);
        return;
    }
    tune_rx(frequency_mhz);
    stop_tx_tone(1);
    rom_pbus_workmode();
    rom_pbus_xpd_tx_off();
    rom_pbus_xpd_rx_on(1);
    rom_set_rxclk_en(1);
    rx_lo_select(rx_lo_plan(frequency_mhz).alternate);
    esp_rom_delay_us(3000);
    gain_apply();
    rx_ready = true;
}

/* The trigger runs from IRAM: after a retune the code is not in the flash cache, and loading it
 * would delay the trigger by several microseconds. */
static bool IRAM_ATTR __attribute__((noinline)) dump_trigger(uint32_t owner, uint32_t ctrl, int64_t *start) {
    *start = esp_timer_get_time();
    REG_WRITE(DUMP_CTRL_REG, 0);
    REG_WRITE(DUMP_LANE_REG, (1u << 6) | (2u << 12) | (3u << 18));
    REG_WRITE(SRAM_OWNER_REG, (owner & ~7u) | 2u | 8u);
    __asm__ volatile("fence rw,rw" ::: "memory");
    REG_WRITE(DUMP_CTRL_REG, ctrl);
    REG_WRITE(DUMP_CTRL_REG, ctrl | DUMP_TRIGGER);
    REG_WRITE(DUMP_CTRL_REG, ctrl);
    return true;
}

/* Everything slow comes before the wait, and the last stretch of it is inside the critical section, so
 * the capture starts within a few microseconds of when. */
static bool acquire_iq(unsigned n, uint32_t rate, int64_t when, int64_t *start) {
    prepare_rx();
    if (!gain_applied) return false;

    for (unsigned j = 0; j < n; j++) IQ_BUFFER[j] = UNWRITTEN;
    if (when - esp_timer_get_time() < 20000)
        while (esp_timer_get_time() < when - 60) {}
    taskENTER_CRITICAL(&capture_mux);
    uint32_t owner = REG_READ(SRAM_OWNER_REG);
    uint32_t ctrl = DUMP_ENABLE | rate | n;
    while (esp_timer_get_time() < when && when - esp_timer_get_time() <= 60) {}
    dump_trigger(owner, ctrl, start);
    while (!(REG_READ(DUMP_CTRL_REG) & DUMP_DONE) && esp_timer_get_time() - *start < DUMP_TIMEOUT_US) {}
    bool done = (REG_READ(DUMP_CTRL_REG) & DUMP_DONE) != 0;
    REG_WRITE(DUMP_CTRL_REG, 0);
    REG_WRITE(SRAM_OWNER_REG, owner);
    __asm__ volatile("fence rw,rw" ::: "memory");
    taskEXIT_CRITICAL(&capture_mux);
    if (!done) return false;
    for (unsigned j = 0; j < n; j++)
        if (IQ_BUFFER[j] == UNWRITTEN) return false;
    return true;
}

bool receiver_tune(unsigned mhz) {
    if (mhz < FREQ_MIN || mhz > FREQ_MAX) return false;
    if (mhz != frequency_mhz) rx_ready = false;
    frequency_mhz = mhz;
    return true;
}

void receiver_gain_auto(void) {
    gain_manual = false;
    if (rx_ready) gain_apply();
}

void receiver_gain_manual(unsigned index) {
    gain_manual = true;
    gain_code = index;
    if (rx_ready) gain_apply();
}

const uint32_t *receiver_capture(unsigned n) {
    int64_t at;
    return receiver_capture_at(n, RECEIVER_16_MSPS, 0, &at);
}

void receiver_prepare(void) { prepare_rx(); }

const uint32_t *receiver_capture_at(unsigned n, receiver_rate_t rate, int64_t when, int64_t *at) {
    if (!n || n > IQ_WORDS) return NULL;
    if (!acquire_iq(n, rate == RECEIVER_40_MSPS ? DUMP_RATE_40 : DUMP_RATE_16, when, at)) return NULL;
    return IQ_BUFFER;
}

bool receiver_start(unsigned mhz) {
    if (!receiver_tune(mhz)) return false;
    /* No NVS: the PHY recalibrates at each start, and nothing is erased or written. */
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.nvs_enable = false;
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_NULL));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous(true));
    ESP_ERROR_CHECK(esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE));
    prepare_rx();
    ESP_LOGI(TAG, "tuned %u MHz, gain max %u, gain %s", frequency_mhz, gain_max_raw(), gain_applied ? "ok" : "failed");
    return gain_applied;
}
