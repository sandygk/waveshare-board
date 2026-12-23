/*
 * SPDX-FileCopyrightText: 2023-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <cstring>
#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_brookesia.hpp"
#include "boost/thread.hpp"
#include "battery.hpp"
#include "board_config.h"
#include "board_sleep.hpp"
#include "close_on_home.hpp"
#include "control_panel.hpp"
#include "display_brightness.hpp"
#include "esp_brookesia_app_orbit.hpp"
#include "esp_brookesia_app_timer.hpp"
#include "home_bar.hpp"
#include "launcher_folders.hpp"
#include "launcher_gesture.hpp"
#include "lcd_flush.hpp"
#include "memory_log.hpp"
#include "orientation.hpp"
#include "screen_idle.hpp"
#include "sd_card.hpp"
#include "stack_watch.hpp"
#include "status_bar_look.hpp"
#include "system_volume.hpp"
#include "usb_upload.hpp"
#include "video_player.hpp"
#include "wifi_station.hpp"
#ifdef ESP_UTILS_LOG_TAG
#   undef ESP_UTILS_LOG_TAG
#endif
#define ESP_UTILS_LOG_TAG "Main"
#include "esp_lib_utils.h"

using namespace esp_brookesia;
using namespace esp_brookesia::gui;
using namespace esp_brookesia::systems::phone;

constexpr bool EXAMPLE_SHOW_MEM_INFO = false;

// The apps the launcher shows, by their registry names, in this order. Every app component is still built
// and registered; the ones missing here are only left off the launcher. Add a name to bring one back:
// "Video". The launcher puts each in its folder (Clocks, Games or Tools: launcher_nav.hpp's group_of), in
// this order within the folder.
const std::vector<std::string> LAUNCHER_APPS = {
    "Photos",
    "Aerials",
    "Timer",
    "Poker",
    "Orbit Duet",
    "4 in a Row",
    "Cameras",
    "Flashlight",
    "Settings",
};

// The status bar clock in 12 hour format without a leading zero ("9:41 PM"). Brookesia's 12 hour mode
// prints the hour as "%02d" and the period as " PM ", so its hour and period labels are rewritten after
// each setClock. The clock is the row of four labels hour, ":", minute, period under the system screen.
static lv_obj_t *s_clock_hour = nullptr;
static lv_obj_t *s_clock_period = nullptr;

static lv_obj_t *find_clock_row(lv_obj_t *obj)
{
    uint32_t n = lv_obj_get_child_count(obj);
    if (n == 4) {
        bool labels = true;
        for (uint32_t i = 0; i < n; i++) {
            labels = labels && lv_obj_check_type(lv_obj_get_child(obj, i), &lv_label_class);
        }
        if (labels && (strcmp(lv_label_get_text(lv_obj_get_child(obj, 1)), ":") == 0)) {
            return obj;
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *found = find_clock_row(lv_obj_get_child(obj, i));
        if (found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

static void set_clock_12h(StatusBar *status_bar, int hour, int minute)
{
    // Only a new minute redraws the clock: Brookesia would set its period label again on every call.
    static status_look::ClockGate s_gate;
    if (!s_gate.changed(hour, minute)) {
        return;
    }
    status_bar->setClock(hour, minute);
    if ((s_clock_hour == nullptr) || (s_clock_period == nullptr)) {
        return;
    }
    char text[8];
    snprintf(text, sizeof(text), "%d", (hour % 12 == 0) ? 12 : hour % 12);
    if (strcmp(lv_label_get_text(s_clock_hour), text) != 0) {
        lv_label_set_text(s_clock_hour, text);
    }
    const char *period = (hour >= 12) ? " PM" : " AM";
    if (strcmp(lv_label_get_text(s_clock_period), period) != 0) {
        lv_label_set_text(s_clock_period, period);
    }
}

static void use_12h_clock(Phone *phone)
{
    StatusBar *status_bar = phone->getDisplay().getStatusBar();
    lv_obj_t *system_screen = static_cast<systems::base::Context *>(phone)->getDisplay().getSystemScreenObject();
    lv_obj_t *row = (system_screen != nullptr) ? find_clock_row(system_screen) : nullptr;
    if ((status_bar == nullptr) || (row == nullptr) || !status_bar->setClockFormat(StatusBar::ClockFormat::FORMAT_12H)) {
        ESP_UTILS_LOGW("Status bar clock not found, it stays in 24 hour format");
        return;
    }
    s_clock_hour = lv_obj_get_child(row, 0);
    s_clock_period = lv_obj_get_child(row, 3);
    ESP_UTILS_LOGI("Status bar clock: 12 hour format");
}

// What is on screen, for screen_idle: Brookesia's active app (none: the launcher) and the Timer's state.
static screen_idle::Screen screen_now(void *ctx)
{
    Phone *phone = (Phone *)ctx;
    systems::base::App *active = phone->getManager().getActiveApp();
    const char *name = (active != nullptr) ? active->getName() : nullptr;
    bool timer_stopped = (name != nullptr) && (strcmp(name, "Aerials Timer") == 0) &&
                         esp_brookesia::apps::timer_app_lets_screen_off();
    screen_idle::Screen screen = screen_idle::classify(name, timer_stopped);
    // One line each time the app on screen changes, so the log shows what the idle rules see.
    static char s_last_name[32] = "?";
    static int s_last_screen = -1;
    const char *shown = (name != nullptr) ? name : "(none, the launcher)";
    if (((int)screen != s_last_screen) || (strncmp(shown, s_last_name, sizeof(s_last_name) - 1) != 0)) {
        s_last_screen = (int)screen;
        strlcpy(s_last_name, shown, sizeof(s_last_name));
        ESP_UTILS_LOGI("Screen idle: active app %s, %s (PSRAM free %u, largest block %u)", shown,
                       screen_idle::may_turn_off(screen) ? "may turn off when idle" : "stays on",
                       (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                       (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    }
    return screen;
}

// The control panel's view of the screen: Brookesia's active app (-1 for the launcher). A change closes the panel.
static int app_now(void *ctx)
{
    systems::base::App *active = ((Phone *)ctx)->getManager().getActiveApp();
    return (active != nullptr) ? active->getId() : -1;
}

// Album Clock, Aerials Clock and the Timer turn with the board; the launcher, its folders and every other app stay
// in the normal orientation (orientation::app_rotates). Checked every 50 ms, so the screen goes back to normal at
// once when one of the three closes.
static void rotation_rule_cb(lv_timer_t *t)
{
    Phone *phone = (Phone *)lv_timer_get_user_data(t);
    systems::base::App *active = phone->getManager().getActiveApp();
    orientation_set_screen_rotates(orientation::app_rotates((active != nullptr) ? active->getName() : nullptr));
}

// screen_idle's sleep callback.
static void sleep_now(void *ctx, const char *why)
{
    board_sleep_start((Phone *)ctx, why);
}

// screen_idle's hibernate callback: a day idle on USB power.
static void hibernate_now(void *ctx, const char *why)
{
    board_sleep_hibernate((Phone *)ctx, why);
}

// screen_idle's power check: the AXP2101's VBUS good bit from the battery task's last reading (every 15 s), so any
// charger counts, not only a data link to the Mac.
static bool usb_power_now(void *ctx)
{
    (void)ctx;
    return battery_usb_power();
}

static bool upload_busy(void *ctx)
{
    (void)ctx;
    return usb_upload_busy();
}

// After a power on with a Timer saved: the Timer opens at once, paused where it was, once the key that
// turned the board on is up again (so its release reaches nothing, and the Timer reads its keys from rest).
static int s_timer_app_id = -1;

static void open_saved_timer_cb(lv_timer_t *t)
{
    if (screen_idle_wake_key_held()) {
        return;
    }
    Phone *phone = (Phone *)lv_timer_get_user_data(t);
    lv_timer_delete(t);
    sleep_logic::TimerSave save;
    if ((s_timer_app_id < 0) || (phone->getManager().getActiveApp() != nullptr) || !board_sleep_take_timer(&save)) {
        return;
    }
    esp_brookesia::apps::timer_app_restore_next_open(save);
    launcher_folders_before_app();
    systems::base::Context::AppEventData event = {
        .id = s_timer_app_id,
        .type = systems::base::Context::AppEventType::START,
        .data = nullptr,
    };
    if (!phone->sendAppEvent(&event)) {
        ESP_UTILS_LOGE("Could not open the saved Timer");
    }
}

extern "C" void app_main(void)
{
    ESP_UTILS_LOGI("Display ESP-Brookesia phone demo");
    // A wake from hibernate by its timer: back to deep sleep at once while USB power is there, a power off when
    // it is gone. Returns only for a normal boot.
    board_sleep_after_hibernate_timer();
    // The board's time zone (board.local, New York when it has none) for the status bar and the Aerials clock. SNTP
    // sets the clock once Wi-Fi is up.
    setenv("TZ", BOARD_TZ, 1);
    tzset();
    if (BOARD_NAME[0] != '\0') {
        ESP_UTILS_LOGI("Board: %s", BOARD_NAME);
    }
    esp_err_t nvs_ret = nvs_flash_init();
    if ((nvs_ret == ESP_ERR_NVS_NO_FREE_PAGES) || (nvs_ret == ESP_ERR_NVS_NEW_VERSION_FOUND)) {
        ESP_UTILS_LOGW("NVS partition needs erasing (%s), erasing it", esp_err_to_name(nvs_ret));
        nvs_flash_erase();
        nvs_ret = nvs_flash_init();
    }
    if (nvs_ret != ESP_OK) {
        ESP_UTILS_LOGE("Init NVS failed: %s, continuing without it", esp_err_to_name(nvs_ret));
    }
    // Once NVS is up: the Timer saved before the last power off, read once and erased from flash at once.
    board_sleep_boot();
    // The volume the control panel set last (100 % until one is saved), for every app's sound.
    system_volume_load();
    sd_card_start();
    usb_upload_set_in_use_check(esp_brookesia::apps::video::player_uses_file);
    usb_upload_start();
    // Before the display and the launcher fill PSRAM: the video buffers stay reserved from here on.
    // The Cameras app borrows them while it is open (player_lend_buffers), like Photos.
    esp_brookesia::apps::video::player_reserve_memory();
    // The LVGL task gets 16 KB of stack in PSRAM (the BSP default is 8 KB in internal RAM): drawing the
    // Aerials overlay pictures with lv_snapshot under the launcher and the first launcher frames left it
    // with about 100 bytes, and internal RAM is what Wi-Fi needs while a video plays. NVS writes from the
    // LVGL task go through settings_store, which runs them on the esp_timer task.
    bsp_display_cfg_t display_cfg = {
        .lv_adapter_cfg = ESP_LV_ADAPTER_DEFAULT_CONFIG(),
        .rotation = ESP_LV_ADAPTER_ROTATE_0,
        .tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_NONE,
        .touch_flags = {
            .swap_xy = 1,
            .mirror_x = 0,
            .mirror_y = 1,
        },
    };
    display_cfg.lv_adapter_cfg.task_stack_size = 16 * 1024;
    display_cfg.lv_adapter_cfg.stack_in_psram = true;
    lv_display_t *disp = bsp_display_start_with_config(&display_cfg);
    ESP_UTILS_CHECK_NULL_EXIT(disp, "Start display failed");
    lcd_flush_install(disp);
    orientation_start();
    battery_start();
    board_sleep_log_power_on();
    // The brightness saved by the Settings app (100 % until one is saved, never below 20 %).
    ESP_UTILS_CHECK_ERROR_EXIT(display_brightness_apply_saved(), "Turn on display backlight failed");

    /* Configure GUI lock */
    LvLock::registerCallbacks([](int timeout_ms) {
        esp_err_t ret = bsp_display_lock(timeout_ms);
        ESP_UTILS_CHECK_FALSE_RETURN(ret == ESP_OK, false, "Lock failed (timeout_ms: %d)", timeout_ms);

        return true;
    }, []() {
        bsp_display_unlock();
        return true;
    });

    /* Create a phone object */
    Phone *phone = new (std::nothrow) Phone();
    ESP_UTILS_CHECK_NULL_EXIT(phone, "Create phone failed");

    {
        // When operating on non-GUI tasks, should acquire a lock before operating on LVGL
        LvLockGuard gui_guard;

        static Stylesheet status_bar_stylesheet = ESP_BROOKESIA_PHONE_DEFAULT_DARK_STYLESHEET();
        status_bar_stylesheet.core.name = "Default Dark 32";
        // The status bar of the original Waveshare OS (480x480 Dark): 40 px bar, 18 px font, 24 px icons, battery label on.
        StatusBar::Data &bar = status_bar_stylesheet.display.status_bar.data;
        bar = STYLESHEET_480_480_DARK_STATUS_BAR_DATA;
        // Even sizes: the clock and the percentage in Montserrat 20 (digits 14 px tall), and both icons drawn
        // 15 px tall from the 36 px images (scaled down, so they stay sharp). The 24 px images at one common
        // size made the Wi-Fi icon 18 px tall and the battery 13 px.
        bar.main.text_font = StyleFont::SIZE(20);
        // No grey strip: the bar draws nothing behind its white text and icons, and the launcher's wallpaper carries
        // the shade from black at the top edge to clear (status_bar_look.hpp). No app shows this bar.
        bar.main.background_color = StyleColor::COLOR_WITH_OPACITY(0x000000, LV_OPA_TRANSP);
        bar.main.text_color = StyleColor::COLOR(0xFFFFFF);
        bar.battery.icon_data.icon = STYLESHEET_DEFAULT_DARK_STATUS_BAR_DATA.battery.icon_data.icon;
        bar.wifi.icon_data.icon = STYLESHEET_DEFAULT_DARK_STATUS_BAR_DATA.wifi.icon_data.icon;
        bar.flags.enable_battery_icon_common_size = 0;
        bar.flags.enable_wifi_icon_common_size = 0;
        bar.battery.icon_data.size = StyleSize::SQUARE(27);
        bar.wifi.icon_data.size = StyleSize::SQUARE(20);
        // Edge offset 32 instead of its 26, so the clock and the battery stay clear of the rounded corners.
        status_bar_stylesheet.display.status_bar.data.area.data[0].layout_column_start_offset = 32;
        status_bar_stylesheet.display.status_bar.data.area.data[1].layout_column_start_offset = 32;
        // One launcher page: Brookesia's launcher is hidden under the folders (launcher_folders.cpp), and it adds a
        // page by itself if its icons ever fill one.
        status_bar_stylesheet.display.app_launcher.data.table.default_num = 1;
        // Apps close when they leave the screen (close_on_home), so one is open at most: starting another
        // closes the open one first, and no 480x480 recents snapshot (450 KB of PSRAM) is taken on home.
        status_bar_stylesheet.core.manager.app.max_running_num = 1;
        status_bar_stylesheet.core.manager.flags.enable_app_save_snapshot = 0;
        // No recents screen (Sandy, 2026-12-06: apps close on their own, so there is nothing to switch to or close):
        // Brookesia opens it on a swipe up from the bottom held longer than duration_short_ms and goes home only on a
        // shorter one, so with every swipe short a long or slow swipe up in an app goes home too. The gesture gate
        // (launcher_gesture.hpp) also marks each of the swipe's moves and its release short. The recents
        // screen object stays (Brookesia reads it without a null check when an app on screen closes itself), never
        // shown.
        status_bar_stylesheet.manager.gesture.threshold.duration_short_ms = launcher::NO_RECENTS_SHORT_SWIPE_MS;
        ESP_UTILS_CHECK_FALSE_EXIT(phone->addStylesheet(status_bar_stylesheet), "Add status bar stylesheet failed");
        ESP_UTILS_CHECK_FALSE_EXIT(phone->activateStylesheet(status_bar_stylesheet), "Activate status bar stylesheet failed");
        const Stylesheet *active = phone->getStylesheet();
        ESP_UTILS_LOGI("Stylesheet \"%s\" active: status bar edge offset %d px, %d launcher page(s)",
                       active->core.name, active->display.status_bar.data.area.data[1].layout_column_start_offset,
                       (int)active->display.app_launcher.data.table.default_num);

        /* Begin the phone */
        ESP_UTILS_CHECK_FALSE_EXIT(phone->begin(), "Begin failed");
        // assert(phone->getDisplay().showContainerBorder() && "Show container border failed");

        /* Init and install apps from registry */
        std::vector<systems::base::Manager::RegistryAppInfo> inited_apps;
        ESP_UTILS_CHECK_FALSE_EXIT(phone->initAppFromRegistry(inited_apps), "Init app registry failed");
        inited_apps.erase(std::remove_if(inited_apps.begin(), inited_apps.end(), [](const auto & info) {
            bool shown = std::find(LAUNCHER_APPS.begin(), LAUNCHER_APPS.end(), std::get<0>(info)) != LAUNCHER_APPS.end();
            if (!shown) {
                ESP_UTILS_LOGI("Leaving %s off the launcher (not in LAUNCHER_APPS)", std::get<0>(info).c_str());
            }
            return !shown;
        }), inited_apps.end());
        std::vector<std::string> order = LAUNCHER_APPS;
        ESP_UTILS_CHECK_FALSE_EXIT(phone->installAppFromRegistry(inited_apps, &order), "Install app registry failed");
        std::vector<std::string> launcher_apps;
        std::vector<int> launcher_ids;
        for (const std::string &name : LAUNCHER_APPS) {
            for (const auto &info : inited_apps) {
                if ((std::get<0>(info) == name) && (std::get<1>(info) != nullptr)) {
                    launcher_apps.push_back(name);
                    launcher_ids.push_back(std::get<1>(info)->getId());
                }
            }
        }
        for (const auto &info : inited_apps) {
            if ((std::get<0>(info) == "Timer") && (std::get<1>(info) != nullptr)) {
                s_timer_app_id = std::get<1>(info)->getId();
            }
        }
        ESP_UTILS_CHECK_FALSE_EXIT(close_on_home_start(phone), "Start close on home failed");
        // No home bar on the launcher; every app hides it and shows it after a touch (home_bar_rule.hpp).
        if (!home_bar_start(phone)) {
            ESP_UTILS_LOGW("Home bar rule not started: the home bar stays on everywhere");
        }
        // Clocks, Games and Tools over Brookesia's launcher, with the highlight First, Middle and Last move.
        bool folders = launcher_folders_start(phone, launcher_apps, launcher_ids);
        use_12h_clock(phone);

        /* Create a timer to update the clock and the battery */
        lv_timer_create([](lv_timer_t *t) {
            time_t now;
            struct tm timeinfo;
            Phone *phone = (Phone *)t->user_data;

            ESP_UTILS_CHECK_NULL_EXIT(phone, "Invalid phone");

            time(&now);
            localtime_r(&now, &timeinfo);

            StatusBar *status_bar = phone->getDisplay().getStatusBar();
            set_clock_12h(status_bar, timeinfo.tm_hour, timeinfo.tm_min);

            // The battery task reads the AXP2101; here only a changed reading is drawn, on the LVGL task.
            static bool s_label_shown = true;
            battery_logic::View battery;
            if (battery_take_view(&battery)) {
                status_bar->setBatteryPercent(battery.charging_icon, battery.percent);
                if (battery.show_label != s_label_shown) {
                    if (battery.show_label) {
                        status_bar->showBatteryPercent();
                    } else {
                        status_bar->hideBatteryPercent();
                    }
                    s_label_shown = battery.show_label;
                }
            }
        }, 1000, phone);

        stack_watch_start();
        orientation_lvgl_start(disp);
        lv_timer_create(rotation_rule_cb, 50, phone);
        // After orientation_lvgl_start: it wraps the touch read that orientation set.
        ScreenIdleConfig idle_cfg;
        idle_cfg.screen_now = screen_now;
        idle_cfg.busy = upload_busy;
        idle_cfg.sleep = sleep_now;
        idle_cfg.usb_power = usb_power_now;
        idle_cfg.hibernate = hibernate_now;
        idle_cfg.ctx = phone;
        idle_cfg.wake_source = board_sleep_wake_source();
        idle_cfg.resting_known = board_sleep_resting_levels(idle_cfg.resting);
        if (folders) {
            idle_cfg.launcher_keys = launcher_folders_keys;
        }
        if (!screen_idle_start(disp, idle_cfg)) {
            ESP_UTILS_LOGW("Screen idle not started: the board stays awake");
        }
        // After screen_idle_start: the panel wraps its touch read (a touch on the panel still counts as activity).
        ControlPanelConfig panel_cfg;
        panel_cfg.app_now = app_now;
        panel_cfg.ctx = phone;
        panel_cfg.send_sheet = lcd_flush_send_sheet;
        panel_cfg.copy_run = lcd_flush_copy_run;
        panel_cfg.send_copy = lcd_flush_send_copy;
        panel_cfg.frame_begin = lcd_flush_frame_begin;
        panel_cfg.frame_end = lcd_flush_frame_end;
        if (!control_panel_start(disp, panel_cfg)) {
            ESP_UTILS_LOGW("Control panel not started: no pull down from the top");
        }
        // The power on time: the launcher's first frame, and the saved Timer when there is one.
        lcd_flush_log_next_frame(board_sleep_boot_text());
        if (board_sleep_has_timer()) {
            lv_timer_create(open_saved_timer_cb, 50, phone);
        }
    }

    memory_log("Main", "after the launcher started, before Wi-Fi");
    wifi_station_start(phone);

    if constexpr (EXAMPLE_SHOW_MEM_INFO) {
        esp_utils::thread_config_guard thread_config({
            .name = "mem_info",
            .stack_size = 4096,
        });
        boost::thread([ = ]() {
            char buffer[128];    /* Make sure buffer is enough for `sprintf` */
            size_t internal_free = 0;
            size_t internal_total = 0;
            size_t external_free = 0;
            size_t external_total = 0;

            while (1) {
                internal_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
                internal_total = heap_caps_get_total_size(MALLOC_CAP_INTERNAL);
                external_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
                external_total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
                sprintf(buffer,
                        "\t           Biggest /     Free /    Total\n"
                        "\t  SRAM : [%8d / %8d / %8d]\n"
                        "\t PSRAM : [%8d / %8d / %8d]",
                        heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), internal_free, internal_total,
                        heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM), external_free, external_total);
                ESP_UTILS_LOGI("\n%s", buffer);

                boost::this_thread::sleep_for(boost::chrono::seconds(5));
            }
        }).detach();
    }
}