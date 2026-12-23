/*
 * SPDX-FileCopyrightText: 2023-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Ported from Waveshare's ESP32-S3-Touch-AMOLED-2.06 examples/factory/components/Settings (commit 3de8684):
 * Settings.cpp, ui/DisplayPage.cpp and ui/AboutPage.cpp. See NOTICE for what changed.
 */
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "lvgl.h"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_psram.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "sdkconfig.h"
#include "esp_brookesia.hpp"
#ifdef ESP_UTILS_LOG_TAG
#   undef ESP_UTILS_LOG_TAG
#endif
#define ESP_UTILS_LOG_TAG "BS:Settings"
#include "esp_lib_utils.h"
#include "password_layout.hpp"
#include "settings_text.hpp"
#include "settings_ui.hpp"
#include "wifi_station.hpp"
#include "wifi_text.hpp"
#include "esp_brookesia_app_settings.hpp"

#define APP_NAME "Settings"

LV_IMG_DECLARE(esp_brookesia_app_icon_launcher_settings_112_112);
LV_IMG_DECLARE(settings_icon_wifi);
LV_IMG_DECLARE(settings_icon_about);
LV_IMG_DECLARE(settings_icon_arrow);
LV_IMG_DECLARE(settings_icon_lock);
LV_IMG_DECLARE(settings_icon_signal_1);
LV_IMG_DECLARE(settings_icon_signal_2);
LV_IMG_DECLARE(settings_icon_signal_3);
LV_IMG_DECLARE(settings_icon_signal_4);

namespace esp_brookesia::apps {

namespace {

namespace ui = settings_ui;

enum class Page : intptr_t {
    ROOT,
    WIFI,
    WIFI_PASSWORD,
    ABOUT,
};

constexpr uint32_t REFRESH_MS = 2000;
constexpr uint32_t WIFI_REFRESH_MS = 500;
constexpr uint32_t FORGET_CONFIRM_MS = 3000;

// The Wi-Fi page's copies of the scan and saved lists, in PSRAM (about 1.2 KB). Rows point into them by index.
struct WifiUi {
    wifi_networks::Network networks[wifi_networks::SCAN_CAP];
    size_t network_count;
    wifi_station::SavedName saved[wifi_networks::CANDIDATE_CAP];
    size_t saved_count;
    // What the boxes show, to rebuild them only when it changes.
    bool shown;
    uint32_t scan_gen;
    uint32_t saved_gen;
    uint32_t attempt_id;
    wifi_station::Attempt attempt;
    wifi_station::Link link;
    char link_ssid[wifi_networks::SSID_MAX + 1];
    // The network the password page is for.
    wifi_networks::Network selected;
    bool submitted;
    // The connect message from before the page was opened is not shown again (coming back from the
    // password page keeps it).
    bool keep_message;
    bool hide_old_message;
    uint32_t old_attempt_id;
    // A Forget button tapped once waits for a second tap.
    int forget_armed;
    uint32_t forget_armed_at;
};

// Everything the pages hold. The objects live in the LVGL heap (PSRAM); this struct is a few pointers.
struct State {
    lv_obj_t *screen = nullptr;
    lv_obj_t *page = nullptr;
    ui::Styles styles = {};
    bool styles_ready = false;
    Page current = Page::ROOT;
    bool switch_pending = false;
    lv_timer_t *refresh = nullptr;
    lv_obj_t *wifi_status = nullptr;
    lv_obj_t *wifi_network = nullptr;
    lv_obj_t *wifi_ip = nullptr;
    lv_obj_t *wifi_signal = nullptr;
    lv_obj_t *wifi_message = nullptr;
    lv_obj_t *wifi_scan_value = nullptr;
    lv_obj_t *wifi_networks_box = nullptr;
    lv_obj_t *wifi_saved_box = nullptr;
    lv_obj_t *wifi_forget_label = nullptr;
    lv_obj_t *wifi_password = nullptr;
    lv_obj_t *wifi_password_title = nullptr;
    lv_obj_t *wifi_eye_label = nullptr;
    lv_obj_t *wifi_list = nullptr;
    lv_obj_t *wifi_spinner = nullptr;
    lv_obj_t *wifi_spinner_label = nullptr;
    WifiUi *wifi = nullptr;
    lv_obj_t *internal_free = nullptr;
    lv_obj_t *internal_lowest = nullptr;
    lv_obj_t *psram_free = nullptr;
    lv_obj_t *uptime = nullptr;
};

State s;

void show_page(Page page);

void stop_refresh(void)
{
    if (s.refresh != nullptr) {
        lv_timer_delete(s.refresh);
        s.refresh = nullptr;
    }
}

void clear_page_pointers(void)
{
    s.wifi_status = nullptr;
    s.wifi_network = nullptr;
    s.wifi_ip = nullptr;
    s.wifi_signal = nullptr;
    s.wifi_message = nullptr;
    s.wifi_scan_value = nullptr;
    s.wifi_networks_box = nullptr;
    s.wifi_saved_box = nullptr;
    s.wifi_forget_label = nullptr;
    s.wifi_password = nullptr;
    s.wifi_password_title = nullptr;
    s.wifi_eye_label = nullptr;
    s.wifi_list = nullptr;
    s.wifi_spinner = nullptr;
    s.wifi_spinner_label = nullptr;
    s.internal_free = nullptr;
    s.internal_lowest = nullptr;
    s.psram_free = nullptr;
    s.uptime = nullptr;
}

// Zeroes the password box's text (the typed text and the shown text) before it is cleared or deleted.
void wipe_password_box(void)
{
    if (s.wifi_password == nullptr) {
        return;
    }
    char *typed = const_cast<char *>(lv_textarea_get_text(s.wifi_password));
    if (typed != nullptr) {
        memset(typed, 0, strlen(typed));
    }
    lv_obj_t *label = lv_textarea_get_label(s.wifi_password);
    char *shown = (label != nullptr) ? lv_label_get_text(label) : nullptr;
    if (shown != nullptr) {
        memset(shown, 0, strlen(shown));
    }
    lv_textarea_set_text(s.wifi_password, "");
}

void delete_page(void)
{
    stop_refresh();
    wipe_password_box();
    if (s.page != nullptr) {
        lv_obj_delete(s.page);
        s.page = nullptr;
    }
    clear_page_pointers();
}

// Page changes run from lv_async_call, so a click never deletes the object that is handling it.
void open_page_async_cb(void *user_data)
{
    s.switch_pending = false;
    if (s.screen == nullptr) {
        return;
    }
    show_page(static_cast<Page>(reinterpret_cast<intptr_t>(user_data)));
}

void close_app_async_cb(void *user_data)
{
    (void)user_data;
    s.switch_pending = false;
    if (s.screen != nullptr) {
        Settings::requestInstance()->closeFromUi();
    }
}

void request_page(Page page)
{
    if (s.switch_pending) {
        return;
    }
    s.switch_pending = true;
    lv_async_call(open_page_async_cb, reinterpret_cast<void *>(static_cast<intptr_t>(page)));
}

void nav_row_cb(lv_event_t *e)
{
    request_page(static_cast<Page>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e))));
}

Page parent_of(Page page)
{
    return (page == Page::WIFI_PASSWORD) ? Page::WIFI : Page::ROOT;
}

void back_button_cb(lv_event_t *e)
{
    (void)e;
    if (s.current != Page::ROOT) {
        request_page(parent_of(s.current));
        return;
    }
    if (!s.switch_pending) {
        s.switch_pending = true;
        lv_async_call(close_app_async_cb, nullptr);
    }
}

void start_refresh(lv_timer_cb_t cb, uint32_t period_ms = REFRESH_MS)
{
    stop_refresh();
    s.refresh = lv_timer_create(cb, period_ms, nullptr);
    cb(s.refresh);
}

// Root page

void build_root(lv_obj_t *list)
{
    ui::add_section(list, "Network", s.styles);
    ui::add_nav_row(list, &settings_icon_wifi, "Wi-Fi", &settings_icon_arrow, s.styles, nav_row_cb,
                    reinterpret_cast<void *>(static_cast<intptr_t>(Page::WIFI)));
    ui::add_section(list, "Device", s.styles);
    ui::add_nav_row(list, &settings_icon_about, "About", &settings_icon_arrow, s.styles, nav_row_cb,
                    reinterpret_cast<void *>(static_cast<intptr_t>(Page::ABOUT)));
}

// Wi-Fi page: the station status, a scan list (tap to connect) and the saved networks (Forget). Network
// names show on screen only and are never logged; a typed password goes to the Wi-Fi task, which keeps it
// in NVS once it connects.

WifiUi *wifi_ui(void)
{
    if (s.wifi == nullptr) {
        s.wifi = static_cast<WifiUi *>(heap_caps_calloc(1, sizeof(WifiUi), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    return s.wifi;
}

bool ui_is_saved(const char *ssid)
{
    WifiUi *w = s.wifi;
    for (size_t i = 0; (w != nullptr) && (i < w->saved_count); ++i) {
        if (wifi_networks::same_ssid(w->saved[i].ssid, ssid)) {
            return true;
        }
    }
    return false;
}

void network_row_cb(lv_event_t *e)
{
    WifiUi *w = s.wifi;
    size_t i = static_cast<size_t>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(e)));
    if ((w == nullptr) || (i >= w->network_count) || s.switch_pending) {
        return;
    }
    const wifi_networks::Network &net = w->networks[i];
    wifi_station::Status st;
    wifi_station::get_status(&st);
    switch (wifi_text::tap_action(net, st, ui_is_saved(net.ssid))) {
    case wifi_text::Tap::CONNECT_OPEN:
        wifi_station::request_connect(net.ssid, "", net.authmode);
        break;
    case wifi_text::Tap::CONNECT_SAVED:
        wifi_station::request_connect(net.ssid, nullptr, net.authmode);
        break;
    case wifi_text::Tap::ASK_PASSWORD:
        w->selected = net;
        request_page(Page::WIFI_PASSWORD);
        break;
    case wifi_text::Tap::NOTHING:
    default:
        break;
    }
}

void forget_cb(lv_event_t *e)
{
    WifiUi *w = s.wifi;
    int i = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    if ((w == nullptr) || (i < 0) || (i >= (int)w->saved_count)) {
        return;
    }
    lv_obj_t *button = static_cast<lv_obj_t *>(lv_event_get_target(e));
    lv_obj_t *label = lv_obj_get_child(button, 0);
    const uint32_t now = lv_tick_get();
    if ((w->forget_armed == i) && (lv_tick_elaps(w->forget_armed_at) < FORGET_CONFIRM_MS)) {
        w->forget_armed = -1;
        s.wifi_forget_label = nullptr;
        wifi_station::request_forget(w->saved[i].ssid);
        if (label != nullptr) {
            lv_label_set_text(label, "Forgetting");
        }
        return;
    }
    if (s.wifi_forget_label != nullptr) {
        lv_label_set_text(s.wifi_forget_label, "Forget");
    }
    w->forget_armed = i;
    w->forget_armed_at = now;
    s.wifi_forget_label = label;
    if (label != nullptr) {
        lv_label_set_text(label, "Tap again");
    }
}

void scan_row_cb(lv_event_t *e)
{
    (void)e;
    wifi_station::request_scan();
}

const void *signal_icon(int rssi)
{
    switch (wifi_text::signal_bars(rssi)) {
    case 4:
        return &settings_icon_signal_4;
    case 3:
        return &settings_icon_signal_3;
    case 2:
        return &settings_icon_signal_2;
    default:
        return &settings_icon_signal_1;
    }
}

void rebuild_networks(const wifi_station::Status &st)
{
    WifiUi *w = s.wifi;
    lv_obj_clean(s.wifi_networks_box);
    w->network_count = wifi_station::get_networks(w->networks, wifi_networks::SCAN_CAP);
    if (w->network_count == 0) {
        lv_obj_t *row = ui::add_plain_row(s.wifi_networks_box, s.styles);
        ui::add_row_label(row, st.scanning ? "Looking for networks" : "No networks found", &lv_font_montserrat_22,
                          ui::COLOR_SECONDARY_TEXT, true);
        return;
    }
    char hint[32];
    for (size_t i = 0; i < w->network_count; ++i) {
        const wifi_networks::Network &net = w->networks[i];
        wifi_text::network_hint(net, st, ui_is_saved(net.ssid), hint, sizeof(hint));
        ui::add_network_row(s.wifi_networks_box, net.ssid, net.security != wifi_networks::Security::OPEN, hint,
                            wifi_text::is_current(net, st), &settings_icon_lock, signal_icon(net.rssi), s.styles,
                            network_row_cb, reinterpret_cast<void *>(static_cast<uintptr_t>(i)));
    }
}

// While a connect asked for here runs, the list hides behind a spinner, as on the original page.
void show_connecting(const wifi_station::Status &st)
{
    if ((s.wifi_list == nullptr) || (s.wifi_spinner == nullptr)) {
        return;
    }
    const bool connecting = st.attempt == wifi_station::Attempt::CONNECTING;
    if (connecting) {
        lv_label_set_text_fmt(s.wifi_spinner_label, "Connecting to %.32s", st.attempt_ssid);
        lv_obj_add_flag(s.wifi_list, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s.wifi_spinner, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s.wifi_spinner_label, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(s.wifi_list, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s.wifi_spinner, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s.wifi_spinner_label, LV_OBJ_FLAG_HIDDEN);
    }
}

void rebuild_saved(void)
{
    WifiUi *w = s.wifi;
    lv_obj_clean(s.wifi_saved_box);
    s.wifi_forget_label = nullptr;
    w->forget_armed = -1;
    w->saved_count = wifi_station::get_saved(w->saved, wifi_networks::CANDIDATE_CAP);
    if (w->saved_count == 0) {
        lv_obj_t *row = ui::add_plain_row(s.wifi_saved_box, s.styles);
        ui::add_row_label(row, "None yet", &lv_font_montserrat_22, ui::COLOR_SECONDARY_TEXT, true);
        return;
    }
    for (size_t i = 0; i < w->saved_count; ++i) {
        const wifi_station::SavedName &saved = w->saved[i];
        ui::add_saved_row(s.wifi_saved_box, saved.ssid, "Built in", s.styles, saved.builtin ? nullptr : forget_cb,
                          reinterpret_cast<void *>(static_cast<intptr_t>(i)));
    }
}

void refresh_wifi_cb(lv_timer_t *t)
{
    (void)t;
    WifiUi *w = s.wifi;
    if ((s.wifi_status == nullptr) || (w == nullptr)) {
        return;
    }
    wifi_station::Status st;
    wifi_station::get_status(&st);

    lv_label_set_text(s.wifi_status, wifi_text::status_word(st));
    const bool has_network = (st.link == wifi_station::Link::CONNECTED) || (st.link == wifi_station::Link::CONNECTING);
    lv_label_set_text_fmt(s.wifi_network, "%.32s", has_network ? st.ssid : "None");
    if ((st.link == wifi_station::Link::CONNECTED) && (st.ip != 0)) {
        esp_ip4_addr_t ip = {.addr = st.ip};
        lv_label_set_text_fmt(s.wifi_ip, IPSTR, IP2STR(&ip));
    } else {
        lv_label_set_text(s.wifi_ip, "None");
    }
    if (st.link == wifi_station::Link::CONNECTED) {
        lv_label_set_text_fmt(s.wifi_signal, "%d dBm, %s", (int)st.rssi, settings_text::signal_word(st.rssi));
    } else {
        lv_label_set_text(s.wifi_signal, "None");
    }

    char message[128];
    wifi_text::attempt_message(st, message, sizeof(message));
    if (wifi_text::message_is_old(st, w->hide_old_message, w->old_attempt_id)) {
        message[0] = '\0';
    }
    lv_label_set_text(s.wifi_message, message);
    lv_obj_set_style_text_color(s.wifi_message, lv_color_hex((st.attempt == wifi_station::Attempt::FAILED) ?
                                ui::COLOR_ERROR : ui::COLOR_SECONDARY_TEXT), LV_PART_MAIN);
    if (message[0] == '\0') {
        lv_obj_add_flag(s.wifi_message, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(s.wifi_message, LV_OBJ_FLAG_HIDDEN);
    }
    lv_label_set_text(s.wifi_scan_value, st.scanning ? "Scanning" : "");
    show_connecting(st);

    if ((s.wifi_forget_label != nullptr) && (w->forget_armed >= 0) &&
            (lv_tick_elaps(w->forget_armed_at) >= FORGET_CONFIRM_MS)) {
        lv_label_set_text(s.wifi_forget_label, "Forget");
        s.wifi_forget_label = nullptr;
        w->forget_armed = -1;
    }

    const bool saved_changed = !w->shown || (w->saved_gen != st.saved_gen);
    const bool list_changed = saved_changed || (w->scan_gen != st.scan_gen) || (w->attempt_id != st.attempt_id) ||
                              (w->attempt != st.attempt) || (w->link != st.link) ||
                              !wifi_networks::same_ssid(w->link_ssid, st.ssid);
    if (saved_changed) {
        rebuild_saved();
    }
    if (list_changed) {
        rebuild_networks(st);
    }
    w->shown = true;
    w->saved_gen = st.saved_gen;
    w->scan_gen = st.scan_gen;
    w->attempt_id = st.attempt_id;
    w->attempt = st.attempt;
    w->link = st.link;
    wifi_networks::copy_ssid(w->link_ssid, st.ssid);
}

void build_wifi(lv_obj_t *list)
{
    WifiUi *w = wifi_ui();
    ui::add_section(list, "Station", s.styles);
    s.wifi_status = ui::add_info_row(list, "Status", "", s.styles);
    s.wifi_network = ui::add_info_row(list, "Network", "", s.styles);
    s.wifi_ip = ui::add_info_row(list, "IP address", "", s.styles);
    s.wifi_signal = ui::add_info_row(list, "Signal", "", s.styles);
    s.wifi_message = ui::add_message_row(list);
    if (w == nullptr) {
        start_refresh(refresh_wifi_cb, WIFI_REFRESH_MS);
        return;
    }
    ui::add_section(list, "Available networks", s.styles);
    s.wifi_scan_value = ui::add_action_row(list, LV_SYMBOL_REFRESH, "Scan", s.styles, scan_row_cb, nullptr);
    s.wifi_networks_box = ui::add_box(list);
    ui::add_section(list, "Saved networks", s.styles);
    s.wifi_saved_box = ui::add_box(list);

    // The original page's spinner (56 px, 4 px arcs, accent), with the network's name under it.
    s.wifi_list = list;
    s.wifi_spinner = lv_spinner_create(s.page);
    lv_obj_set_size(s.wifi_spinner, 56, 56);
    lv_obj_align(s.wifi_spinner, LV_ALIGN_CENTER, 0, 8);
    lv_obj_set_style_arc_width(s.wifi_spinner, 4, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s.wifi_spinner, 4, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s.wifi_spinner, lv_color_hex(ui::COLOR_ACCENT), LV_PART_INDICATOR);
    lv_obj_add_flag(s.wifi_spinner, LV_OBJ_FLAG_HIDDEN);
    s.wifi_spinner_label = lv_label_create(s.page);
    lv_label_set_long_mode(s.wifi_spinner_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(s.wifi_spinner_label, lv_obj_get_width(s.page) - ui::EDGE_MARGIN * 2);
    lv_obj_set_style_text_align(s.wifi_spinner_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(s.wifi_spinner_label, &lv_font_montserrat_22, LV_PART_MAIN);
    lv_obj_set_style_text_color(s.wifi_spinner_label, lv_color_hex(ui::COLOR_SECONDARY_TEXT), LV_PART_MAIN);
    lv_obj_align(s.wifi_spinner_label, LV_ALIGN_CENTER, 0, 64);
    lv_obj_add_flag(s.wifi_spinner_label, LV_OBJ_FLAG_HIDDEN);
    w->shown = false;
    w->forget_armed = -1;
    wifi_station::Status st;
    wifi_station::get_status(&st);
    w->hide_old_message = !w->keep_message;
    w->old_attempt_id = st.attempt_id;
    w->keep_message = false;
    wifi_station::request_scan();
    start_refresh(refresh_wifi_cb, WIFI_REFRESH_MS);
}

// Password page, after the original WLAN page: "Connect to <name>", the password box with "Enter
// password..." and the keyboard, in the original's colors. Added here: a Show button, Cancel and Connect
// buttons, a length check, and the 32 px inset from the round corners.

void password_submit(void)
{
    WifiUi *w = s.wifi;
    if ((w == nullptr) || (s.wifi_password == nullptr) || w->submitted || s.switch_pending) {
        return;
    }
    const char *typed = lv_textarea_get_text(s.wifi_password);
    if (!wifi_networks::password_ok(typed, w->selected.authmode)) {
        lv_label_set_text(s.wifi_password_title, wifi_text::password_hint(w->selected.authmode));
        lv_obj_set_style_text_color(s.wifi_password_title, lv_color_hex(ui::COLOR_ERROR), LV_PART_MAIN);
        return;
    }
    w->submitted = true;
    w->keep_message = true;
    wifi_station::request_connect(w->selected.ssid, typed, w->selected.authmode);
    wipe_password_box();
    request_page(Page::WIFI);
}

void password_cancel(void)
{
    if (s.wifi != nullptr) {
        s.wifi->keep_message = true;
    }
    wipe_password_box();
    request_page(Page::WIFI);
}

void password_keyboard_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY) {
        password_submit();
    } else if (code == LV_EVENT_CANCEL) {
        password_cancel();
    }
}

void connect_button_cb(lv_event_t *e)
{
    (void)e;
    password_submit();
}

void cancel_button_cb(lv_event_t *e)
{
    (void)e;
    password_cancel();
}

void show_password_cb(lv_event_t *e)
{
    (void)e;
    if (s.wifi_password == nullptr) {
        return;
    }
    const bool hidden = lv_textarea_get_password_mode(s.wifi_password);
    lv_textarea_set_password_mode(s.wifi_password, !hidden);
    lv_label_set_text(s.wifi_eye_label, hidden ? LV_SYMBOL_EYE_CLOSE : LV_SYMBOL_EYE_OPEN);
}

void build_wifi_password(lv_obj_t *page)
{
    WifiUi *w = s.wifi;
    if (w == nullptr) {
        return;
    }
    w->submitted = false;
    lv_obj_update_layout(page);
    const lv_coord_t width = lv_obj_get_width(page) - ui::EDGE_MARGIN * 2;
    const lv_coord_t header_bottom = ui::HEADER_TOP + ui::HEADER_HEIGHT;
    constexpr lv_coord_t TITLE_HEIGHT = 30;
    constexpr lv_coord_t BOX_HEIGHT = 64;
    constexpr lv_coord_t BUTTON_HEIGHT = 56;
    constexpr lv_coord_t GAP = 10;

    s.wifi_password_title = lv_label_create(page);
    lv_label_set_text_fmt(s.wifi_password_title, "Connect to %.32s", w->selected.ssid);
    lv_label_set_long_mode(s.wifi_password_title, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(s.wifi_password_title, width);
    lv_obj_set_style_text_font(s.wifi_password_title, &lv_font_montserrat_24, LV_PART_MAIN);
    lv_obj_set_style_text_color(s.wifi_password_title, lv_color_hex(ui::COLOR_PRIMARY_TEXT), LV_PART_MAIN);
    lv_obj_set_pos(s.wifi_password_title, ui::EDGE_MARGIN, header_bottom + GAP);

    const lv_coord_t box_top = header_bottom + GAP + TITLE_HEIGHT + 4;
    s.wifi_password = lv_textarea_create(page);
    lv_textarea_set_one_line(s.wifi_password, true);
    lv_textarea_set_password_mode(s.wifi_password, true);
    lv_textarea_set_password_show_time(s.wifi_password, 1500);
    lv_textarea_set_max_length(s.wifi_password, wifi_networks::PASSWORD_MAX);
    lv_textarea_set_placeholder_text(s.wifi_password, "Enter password...");
    lv_obj_set_size(s.wifi_password, width - BOX_HEIGHT - GAP, BOX_HEIGHT);
    lv_obj_set_pos(s.wifi_password, ui::EDGE_MARGIN, box_top);
    lv_obj_set_style_bg_color(s.wifi_password, lv_color_hex(ui::COLOR_SURFACE), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s.wifi_password, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s.wifi_password, lv_color_hex(ui::COLOR_BORDER), LV_PART_MAIN);
    lv_obj_set_style_border_width(s.wifi_password, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(s.wifi_password, 6, LV_PART_MAIN);
    lv_obj_set_style_text_color(s.wifi_password, lv_color_hex(ui::COLOR_PRIMARY_TEXT), LV_PART_MAIN);
    lv_obj_set_style_text_color(s.wifi_password, lv_color_hex(ui::COLOR_SECONDARY_TEXT), LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_text_font(s.wifi_password, &lv_font_montserrat_22, LV_PART_MAIN);
    lv_obj_set_style_text_font(s.wifi_password, &lv_font_montserrat_22, LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_bg_color(s.wifi_password, lv_color_white(), LV_PART_CURSOR);
    lv_obj_set_style_bg_opa(s.wifi_password, LV_OPA_COVER, LV_PART_CURSOR);
    lv_obj_add_state(s.wifi_password, LV_STATE_FOCUSED);
    lv_obj_add_event_cb(s.wifi_password, password_keyboard_cb, LV_EVENT_READY, nullptr);

    lv_obj_t *eye = lv_button_create(page);
    lv_obj_set_size(eye, BOX_HEIGHT, BOX_HEIGHT);
    lv_obj_set_pos(eye, ui::EDGE_MARGIN + width - BOX_HEIGHT, box_top);
    lv_obj_set_style_radius(eye, 6, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(eye, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(eye, lv_color_hex(ui::COLOR_SURFACE), LV_PART_MAIN);
    lv_obj_set_style_bg_color(eye, lv_color_hex(ui::COLOR_SURFACE_PRESSED), LV_STATE_PRESSED);
    lv_obj_add_event_cb(eye, show_password_cb, LV_EVENT_CLICKED, nullptr);
    s.wifi_eye_label = lv_label_create(eye);
    lv_label_set_text(s.wifi_eye_label, LV_SYMBOL_EYE_OPEN);
    lv_obj_set_style_text_font(s.wifi_eye_label, &lv_font_montserrat_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(s.wifi_eye_label, lv_color_hex(ui::COLOR_PRIMARY_TEXT), LV_PART_MAIN);
    lv_obj_center(s.wifi_eye_label);

    const lv_coord_t buttons_top = box_top + BOX_HEIGHT + GAP;
    const lv_coord_t button_width = (width - GAP) / 2;
    ui::add_page_button(page, "Cancel", false, ui::EDGE_MARGIN, buttons_top, button_width, BUTTON_HEIGHT,
                        cancel_button_cb);
    ui::add_page_button(page, "Connect", true, ui::EDGE_MARGIN + button_width + GAP, buttons_top, button_width,
                        BUTTON_HEIGHT, connect_button_cb);

    // The original's keyboard colors: 0x181818 behind keys of 0x333333 with 0x555555 edges.
    const password_layout::Rect kb = password_layout::keyboard_rect(
                                         lv_obj_get_width(page), lv_obj_get_height(page), buttons_top + BUTTON_HEIGHT + GAP);
    lv_obj_t *keyboard = lv_keyboard_create(page);
    lv_obj_set_size(keyboard, kb.w, kb.h);
    lv_obj_align(keyboard, LV_ALIGN_TOP_LEFT, kb.x, kb.y);
    lv_keyboard_set_mode(keyboard, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_keyboard_set_textarea(keyboard, s.wifi_password);
    lv_obj_set_style_bg_color(keyboard, lv_color_hex(0x181818), LV_PART_MAIN);
    lv_obj_set_style_border_color(keyboard, lv_color_hex(ui::COLOR_BORDER), LV_PART_MAIN);
    lv_obj_set_style_border_width(keyboard, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(keyboard, 6, LV_PART_MAIN);
    lv_obj_set_style_bg_color(keyboard, lv_color_hex(0x333333), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(keyboard, lv_color_hex(0x555555),
                              (lv_style_selector_t)LV_PART_ITEMS | (lv_style_selector_t)LV_STATE_PRESSED);
    lv_obj_set_style_text_color(keyboard, lv_color_hex(ui::COLOR_PRIMARY_TEXT), LV_PART_ITEMS);
    lv_obj_set_style_text_font(keyboard, &lv_font_montserrat_20, LV_PART_ITEMS);
    lv_obj_set_style_border_color(keyboard, lv_color_hex(0x555555), LV_PART_ITEMS);
    lv_obj_set_style_border_width(keyboard, 1, LV_PART_ITEMS);
    lv_obj_set_style_radius(keyboard, 4, LV_PART_ITEMS);
    lv_obj_add_event_cb(keyboard, password_keyboard_cb, LV_EVENT_READY, nullptr);
    lv_obj_add_event_cb(keyboard, password_keyboard_cb, LV_EVENT_CANCEL, nullptr);
}

// About page

void refresh_about_cb(lv_timer_t *t)
{
    (void)t;
    if (s.internal_free == nullptr) {
        return;
    }
    char buf[32];
    settings_text::format_size(heap_caps_get_free_size(MALLOC_CAP_INTERNAL), buf, sizeof(buf));
    lv_label_set_text(s.internal_free, buf);
    settings_text::format_size(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), buf, sizeof(buf));
    lv_label_set_text(s.internal_lowest, buf);
    settings_text::format_size(heap_caps_get_free_size(MALLOC_CAP_SPIRAM), buf, sizeof(buf));
    lv_label_set_text(s.psram_free, buf);
    settings_text::format_uptime(esp_timer_get_time() / 1000000, buf, sizeof(buf));
    lv_label_set_text(s.uptime, buf);
}

void build_about(lv_obj_t *list)
{
    const esp_app_desc_t *desc = esp_app_get_description();
    char buf[48];

    ui::add_section(list, "Software", s.styles);
    ui::add_info_row(list, "Firmware", desc->version, s.styles);
    snprintf(buf, sizeof(buf), "%.16s %.16s", desc->date, desc->time);
    ui::add_info_row(list, "Built", buf, s.styles);
    ui::add_info_row(list, "ESP-IDF", desc->idf_ver, s.styles);
    ui::add_info_row(list, "UI", "ESP-Brookesia", s.styles);

    ui::add_section(list, "Hardware", s.styles);
    ui::add_info_row(list, "Board", "ESP32-S3-Touch-AMOLED-2.16", s.styles);
    esp_chip_info_t chip = {};
    esp_chip_info(&chip);
    char rev[12];
    settings_text::format_revision(chip.revision, rev, sizeof(rev));
    snprintf(buf, sizeof(buf), "%s %s, %d cores", (chip.model == CHIP_ESP32S3) ? "ESP32-S3" : CONFIG_IDF_TARGET, rev,
             (int)chip.cores);
    ui::add_info_row(list, "Chip", buf, s.styles);
    ui::add_info_row(list, "Flash", CONFIG_ESPTOOLPY_FLASHSIZE, s.styles);
    settings_text::format_size(esp_psram_get_size(), buf, sizeof(buf));
    ui::add_info_row(list, "PSRAM", buf, s.styles);

    ui::add_section(list, "Memory", s.styles);
    s.internal_free = ui::add_info_row(list, "Internal free", "", s.styles);
    s.internal_lowest = ui::add_info_row(list, "Internal lowest", "", s.styles);
    s.psram_free = ui::add_info_row(list, "PSRAM free", "", s.styles);
    s.uptime = ui::add_info_row(list, "Uptime", "", s.styles);
    start_refresh(refresh_about_cb);
}

void show_page(Page page)
{
    delete_page();
    s.current = page;
    s.page = ui::create_page(s.screen);

    const char *title = "Settings";
    switch (page) {
    case Page::WIFI:
        title = "Wi-Fi";
        break;
    case Page::WIFI_PASSWORD:
        title = (s.wifi != nullptr) ? s.wifi->selected.ssid : "Wi-Fi";
        break;
    case Page::ABOUT:
        title = "About";
        break;
    case Page::ROOT:
    default:
        break;
    }
    ui::create_header(s.page, title, back_button_cb);
    if (page == Page::WIFI_PASSWORD) {
        build_wifi_password(s.page);
        return;
    }
    lv_obj_t *list = ui::create_content_list(s.page, s.styles);

    switch (page) {
    case Page::WIFI:
        build_wifi(list);
        break;
    case Page::ABOUT:
        build_about(list);
        break;
    case Page::ROOT:
    default:
        build_root(list);
        break;
    }
}

} // namespace

Settings *Settings::_instance = nullptr;

Settings *Settings::requestInstance(bool use_status_bar, bool use_navigation_bar)
{
    if (_instance == nullptr) {
        _instance = new Settings(use_status_bar, use_navigation_bar);
    }
    return _instance;
}

Settings::Settings(bool use_status_bar, bool use_navigation_bar):
    App(APP_NAME, &esp_brookesia_app_icon_launcher_settings_112_112, true, use_status_bar, use_navigation_bar)
{
}

Settings::~Settings()
{
}

bool Settings::closeFromUi(void)
{
    return notifyCoreClosed();
}

bool Settings::run(void)
{
    ESP_UTILS_LOGD("Run");
    if (!s.styles_ready) {
        ui::init_styles(s.styles);
        s.styles_ready = true;
    }
    s.screen = lv_screen_active();
    s.page = nullptr;
    s.switch_pending = false;
    clear_page_pointers();
    show_page(Page::ROOT);
    return true;
}

bool Settings::back(void)
{
    ESP_UTILS_LOGD("Back");
    if (s.current != Page::ROOT) {
        show_page(parent_of(s.current));
        return true;
    }
    ESP_UTILS_CHECK_FALSE_RETURN(notifyCoreClosed(), false, "Notify core closed failed");
    return true;
}

bool Settings::close(void)
{
    ESP_UTILS_LOGD("Close");
    delete_page();
    s.screen = nullptr;
    s.current = Page::ROOT;
    if (s.styles_ready) {
        ui::reset_styles(s.styles);
        s.styles_ready = false;
    }
    return true;
}

bool Settings::pause(void)
{
    ESP_UTILS_LOGD("Pause");
    if (s.refresh != nullptr) {
        lv_timer_pause(s.refresh);
    }
    return true;
}

bool Settings::resume(void)
{
    ESP_UTILS_LOGD("Resume");
    if (s.refresh != nullptr) {
        lv_timer_resume(s.refresh);
        lv_timer_ready(s.refresh);
    }
    return true;
}

ESP_UTILS_REGISTER_PLUGIN_WITH_CONSTRUCTOR(systems::base::App, Settings, APP_NAME, []()
{
    return std::shared_ptr<Settings>(Settings::requestInstance(), [](Settings * p) {});
})

} // namespace esp_brookesia::apps
