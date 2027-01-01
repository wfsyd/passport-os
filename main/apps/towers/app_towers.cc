// Towers app: hands the badge over to the separate scanner image in the
// "towers" OTA slot. This file holds no scanner code. It selects that slot and
// restarts. The scanner erases otadata on its first action, so every later
// reset (including a crash or power cut) returns to passport-os.
// The ~800 KB slot validation runs in a short task, never on the input callback
// or under the LVGL lock.
#include "apps/app_base.h"
#include "launcher/app_registry.h"
#include "launcher/timer_resume.h"
#include "bsp_battery.h"
#include "bsp_display.h"
#include "app_fonts.h"
#include "ui_pixel.h"
#include "wifi_manager.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <atomic>
#include <cstring>

namespace {

constexpr char kTag[] = "towers";
constexpr uint32_t kBootStack = 4096;  // image check streams the slot through a hash
constexpr uint32_t kNoticeMs = 400;    // same pause clean_launch() gives its notice

// True while the boot task owns the switch. prepare_stop() reads it, so leaving
// the app waits for the task, and a second OK press is ignored.
std::atomic<bool> s_busy{false};

// LVGL-side state; only touched with the LVGL lock held.
bool s_installed = false;
lv_obj_t *s_screen = nullptr;
lv_timer_t *s_timer = nullptr;
lv_obj_t *s_line1 = nullptr;    // 16 px CJK body
lv_obj_t *s_line2 = nullptr;    // 16 px CJK body
lv_obj_t *s_line3 = nullptr;    // 14 px English
lv_obj_t *s_primary = nullptr;  // footer, left
lv_obj_t *s_wifi_bars[3] = {nullptr, nullptr, nullptr};
ui_pixel_battery_t s_battery{};

const esp_partition_t *find_scanner() {
    return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, "towers");
}

void set_text(lv_obj_t *obj, const char *text) {
    if (obj && std::strcmp(lv_label_get_text(obj), text) != 0) lv_label_set_text(obj, text);
}

void show_ready() {
    set_text(s_line1, "设备将重启进入扫描程序");
    set_text(s_line2, "扫描时关闭 Wi-Fi，确定返回");
    set_text(s_line3, "Restarts into tower scanner");
    set_text(s_primary, "确定开始");
}

void show_missing() {
    set_text(s_line1, "未安装扫描程序");
    set_text(s_line2, "");
    set_text(s_line3, "Scanner not installed");
    set_text(s_primary, "");
}

void show_restarting() {
    set_text(s_line1, "正在进入扫描程序");
    set_text(s_line2, "设备即将重启");
    set_text(s_line3, "");
    set_text(s_primary, "");
}

lv_obj_t *centered(const char *text, const lv_font_t *font, uint32_t color, int y) {
    lv_obj_t *o = lv_label_create(s_screen);
    lv_label_set_text(o, text);
    lv_obj_set_style_text_font(o, font, 0);
    lv_obj_set_style_text_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(o, LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(o, 12, y);
    lv_obj_set_size(o, 216, 24);
    return o;
}

void refresh_top() {
    ui_pixel_battery_set(&s_battery, bsp_battery_soc());
    const bool wifi_ok = WifiManager::GetInstance().IsConnected();
    int bars = 0;
    uint32_t wifi_col = UI_TEXT_DIM;
    if (wifi_ok) {
        const int rssi = WifiManager::GetInstance().GetRssi();
        bars = rssi >= -60 ? 3 : (rssi >= -75 ? 2 : 1);
        wifi_col = UI_TEXT;
    }
    ui_pixel_wifi_bars_set(s_wifi_bars, bars, wifi_col);
}

void tick(lv_timer_t *) {
    if (app_registry_screen_is_on()) refresh_top();
}

// Runs the slot check and, on success, restarts. Nothing here touches LVGL
// without the lock, and the lock is never held across the wait or the restart.
void boot_task(void *) {
    const esp_partition_t *scanner = find_scanner();
    const esp_err_t err = scanner ? esp_ota_set_boot_partition(scanner) : ESP_ERR_NOT_FOUND;
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "scanner not started: %s", esp_err_to_name(err));
        if (bsp_lvgl_lock(1000)) {
            if (s_screen) {
                s_installed = false;
                show_missing();
            }
            bsp_lvgl_unlock();
        }
        s_busy = false;
        vTaskDelete(nullptr);
        return;
    }
    ESP_LOGW(kTag, "scanner selected; restarting into it");
    // The restart notice is already on screen (drawn by on_key). Give the
    // panel time to flush it, then save timers as clean_launch() does.
    vTaskDelay(pdMS_TO_TICKS(kNoticeMs));
    timers_save_for_restart();
    esp_restart();
}

void init() {}

void start() {
    if (!bsp_lvgl_lock(1000)) return;
    if (s_screen) { bsp_lvgl_unlock(); return; }
    s_installed = find_scanner() != nullptr;
    s_screen = lv_obj_create(nullptr);
    ui_pixel_background(s_screen);
    lv_obj_t *top = ui_pixel_top_bar(s_screen);
    ui_pixel_wifi_bars_create(top, UI_STATUS_WIFI_X, 18, s_wifi_bars);
    lv_obj_t *name = ui_pixel_label(top, "手机信号", &buddy_font_16, UI_TEXT);
    lv_obj_align(name, LV_ALIGN_LEFT_MID, 42, 0);
    s_battery = ui_pixel_battery_create(top, UI_STATUS_BATTERY_X, 6, UI_TEXT, &lv_font_montserrat_14);

    s_line1 = centered("", &buddy_font_16, UI_TEXT, 72);
    s_line2 = centered("", &buddy_font_16, UI_TEXT_DIM, 100);
    s_line3 = centered("", &lv_font_montserrat_14, UI_TEXT_DIM, 128);
    s_primary = ui_pixel_footer(s_screen, "", "长按确定返回", &buddy_font_16);
    if (s_installed) show_ready();
    else show_missing();
    refresh_top();
    lv_screen_load(s_screen);
    s_timer = lv_timer_create(tick, 1000, nullptr);
    ESP_LOGI(kTag, "started; scanner %s", s_installed ? "present" : "missing");
    bsp_lvgl_unlock();
}

void stop() {
    if (!bsp_lvgl_lock(-1)) return;
    if (s_timer) { lv_timer_delete(s_timer); s_timer = nullptr; }
    if (s_screen) { lv_obj_delete(s_screen); s_screen = nullptr; }
    s_line1 = s_line2 = s_line3 = s_primary = nullptr;
    s_wifi_bars[0] = s_wifi_bars[1] = s_wifi_bars[2] = nullptr;
    s_battery = {};
    bsp_lvgl_unlock();
}

bool prepare_stop() { return !s_busy.load(); }

void on_key(uint8_t btn, app_btn_event_t event, uint16_t) {
    if (btn != BSP_BTN_OK || event != BTN_EVT_CLICK || !bsp_lvgl_lock(500)) return;
    // Only the first press wins; a second press while the task runs is ignored.
    if (s_screen && s_installed && !s_busy.exchange(true)) {
        show_restarting();
        if (xTaskCreate(boot_task, "towers_boot", kBootStack, nullptr, 3, nullptr) != pdPASS) {
            ESP_LOGE(kTag, "no memory for scanner boot task");
            s_busy = false;
            show_ready();
        }
    }
    bsp_lvgl_unlock();
}

}  // namespace

extern const passport_app_t g_towers_app = {
    .id = APP_ID_TOWERS,
    .name = "手机信号",
    .en_name = "Towers",
    .desc = "重启进入扫描程序\n扫描时关闭 Wi-Fi",
    .tag = "CELL",
    .theme_color = 0x7FD3C7,
    .init = init,
    .start = start,
    .stop = stop,
    .on_key = on_key,
    .prepare_stop = prepare_stop,
};
