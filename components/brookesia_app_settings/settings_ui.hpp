/*
 * SPDX-FileCopyrightText: 2023-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * From Waveshare's ESP32-S3-Touch-AMOLED-2.06 examples/factory/components/Settings/ui/SettingsUI.hpp
 * (commit 3de8684). Changed: margins set for the 480 x 480 panel instead of the round and tall screen
 * checks, a switch row and a slider panel added, styles kept in one struct.
 */
#pragma once

#include "lvgl.h"

namespace esp_brookesia::apps::settings_ui {

constexpr lv_coord_t HEADER_TOP = 12;
constexpr lv_coord_t HEADER_HEIGHT = 72;
constexpr lv_coord_t HORIZONTAL_MARGIN = 28;
constexpr lv_coord_t CONTENT_TOP_GAP = 8;
constexpr lv_coord_t CONTENT_BOTTOM_MARGIN = 16;
constexpr lv_coord_t ROW_HEIGHT = 76;
constexpr lv_coord_t TWO_LINE_ROW_HEIGHT = 92;

constexpr uint32_t COLOR_BACKGROUND = 0x000000;
constexpr uint32_t COLOR_SURFACE = 0x242426;
constexpr uint32_t COLOR_SURFACE_PRESSED = 0x343438;
constexpr uint32_t COLOR_BORDER = 0x3A3A3C;
constexpr uint32_t COLOR_PRIMARY_TEXT = 0xFFFFFF;
constexpr uint32_t COLOR_SECONDARY_TEXT = 0xA7A7AD;
constexpr uint32_t COLOR_ACCENT = 0x00BFFF;
constexpr uint32_t COLOR_TRACK = 0x505050;
constexpr uint32_t COLOR_ERROR = 0xFF6B6B;

// Inset from the left and right edges for content near the top and bottom (the screen corners are round).
constexpr lv_coord_t EDGE_MARGIN = 32;

struct Styles {
    lv_style_t list;
    lv_style_t row;
    lv_style_t section;
    lv_style_t pressed;
};

inline void init_styles(Styles &s)
{
    lv_style_init(&s.list);
    lv_style_set_pad_all(&s.list, 0);
    lv_style_set_pad_row(&s.list, 6);
    lv_style_set_border_width(&s.list, 0);
    lv_style_set_radius(&s.list, 0);
    lv_style_set_bg_color(&s.list, lv_color_hex(COLOR_BACKGROUND));
    lv_style_set_bg_opa(&s.list, LV_OPA_TRANSP);

    lv_style_init(&s.row);
    lv_style_set_height(&s.row, ROW_HEIGHT);
    lv_style_set_pad_hor(&s.row, 18);
    lv_style_set_pad_ver(&s.row, 10);
    lv_style_set_pad_column(&s.row, 14);
    lv_style_set_flex_cross_place(&s.row, LV_FLEX_ALIGN_CENTER);
    lv_style_set_flex_track_place(&s.row, LV_FLEX_ALIGN_CENTER);
    lv_style_set_border_width(&s.row, 0);
    lv_style_set_radius(&s.row, 10);
    lv_style_set_bg_color(&s.row, lv_color_hex(COLOR_SURFACE));
    lv_style_set_bg_opa(&s.row, LV_OPA_COVER);
    lv_style_set_text_font(&s.row, &lv_font_montserrat_26);
    lv_style_set_text_color(&s.row, lv_color_hex(COLOR_PRIMARY_TEXT));

    lv_style_init(&s.section);
    lv_style_set_text_font(&s.section, &lv_font_montserrat_20);
    lv_style_set_text_color(&s.section, lv_color_hex(COLOR_SECONDARY_TEXT));
    lv_style_set_bg_color(&s.section, lv_color_hex(COLOR_BACKGROUND));
    lv_style_set_bg_opa(&s.section, LV_OPA_TRANSP);
    lv_style_set_pad_left(&s.section, 4);
    lv_style_set_pad_right(&s.section, 4);
    lv_style_set_pad_top(&s.section, 14);
    lv_style_set_pad_bottom(&s.section, 4);

    lv_style_init(&s.pressed);
    lv_style_set_bg_color(&s.pressed, lv_color_hex(COLOR_SURFACE_PRESSED));
    lv_style_set_bg_opa(&s.pressed, LV_OPA_COVER);
    lv_style_set_text_color(&s.pressed, lv_color_hex(COLOR_PRIMARY_TEXT));
}

inline void reset_styles(Styles &s)
{
    lv_style_reset(&s.list);
    lv_style_reset(&s.row);
    lv_style_reset(&s.section);
    lv_style_reset(&s.pressed);
}

// A full screen black page on the app's screen.
inline lv_obj_t *create_page(lv_obj_t *screen)
{
    lv_obj_set_style_bg_color(screen, lv_color_hex(COLOR_BACKGROUND), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *page = lv_obj_create(screen);
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, lv_pct(100), lv_pct(100));
    lv_obj_center(page);
    lv_obj_set_style_bg_color(page, lv_color_hex(COLOR_BACKGROUND), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(page, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    return page;
}

// The title bar with a back arrow that calls back_cb.
inline void create_header(lv_obj_t *page, const char *title, lv_event_cb_t back_cb)
{
    lv_obj_t *header = lv_obj_create(page);
    lv_obj_remove_style_all(header);
    lv_obj_set_size(header, lv_pct(100), HEADER_HEIGHT);
    lv_obj_align(header, LV_ALIGN_TOP_MID, 0, HEADER_TOP);
    lv_obj_set_style_border_width(header, 1, LV_PART_MAIN);
    lv_obj_set_style_border_side(header, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_color(header, lv_color_hex(COLOR_BORDER), LV_PART_MAIN);
    lv_obj_clear_flag(header, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *back_button = lv_button_create(header);
    lv_obj_set_size(back_button, 56, 56);
    lv_obj_align(back_button, LV_ALIGN_LEFT_MID, HORIZONTAL_MARGIN - 8, 0);
    lv_obj_set_style_radius(back_button, 10, LV_PART_MAIN);
    lv_obj_set_style_border_width(back_button, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(back_button, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(back_button, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_bg_color(back_button, lv_color_hex(COLOR_SURFACE_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(back_button, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_ext_click_area(back_button, 12);
    lv_obj_add_event_cb(back_button, back_cb, LV_EVENT_CLICKED, nullptr);

    lv_obj_t *back_icon = lv_label_create(back_button);
    lv_label_set_text(back_icon, LV_SYMBOL_LEFT);
    lv_obj_set_style_text_font(back_icon, &lv_font_montserrat_30, LV_PART_MAIN);
    lv_obj_set_style_text_color(back_icon, lv_color_hex(COLOR_PRIMARY_TEXT), LV_PART_MAIN);
    lv_obj_center(back_icon);

    lv_obj_t *title_label = lv_label_create(header);
    lv_label_set_text(title_label, title);
    lv_label_set_long_mode(title_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(title_label, lv_pct(70));
    lv_obj_set_style_text_font(title_label, &lv_font_montserrat_30, LV_PART_MAIN);
    lv_obj_set_style_text_color(title_label, lv_color_hex(COLOR_PRIMARY_TEXT), LV_PART_MAIN);
    lv_obj_align(title_label, LV_ALIGN_LEFT_MID, HORIZONTAL_MARGIN + 64, 0);
}

// The scrolling list under the header.
inline lv_obj_t *create_content_list(lv_obj_t *page, Styles &styles)
{
    lv_obj_update_layout(page);
    const lv_coord_t top = HEADER_TOP + HEADER_HEIGHT + CONTENT_TOP_GAP;
    lv_coord_t width = lv_obj_get_width(page) - HORIZONTAL_MARGIN * 2;
    lv_coord_t height = lv_obj_get_height(page) - top - CONTENT_BOTTOM_MARGIN;
    if (width < 1) {
        width = 1;
    }
    if (height < 1) {
        height = 1;
    }

    lv_obj_t *list = lv_list_create(page);
    lv_obj_set_size(list, width, height);
    lv_obj_align(list, LV_ALIGN_TOP_MID, 0, top);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_style(list, &styles.list, LV_PART_MAIN);
    return list;
}

inline lv_obj_t *add_section(lv_obj_t *list, const char *text, Styles &styles)
{
    lv_obj_t *section = lv_list_add_text(list, text);
    lv_obj_add_style(section, &styles.section, LV_PART_MAIN);
    return section;
}

// A row that opens a page: icon, name, arrow. The name is kept as the button's user data.
inline lv_obj_t *add_nav_row(
    lv_obj_t *list, const void *icon, const char *text, const void *arrow, Styles &styles, lv_event_cb_t cb,
    void *user_data)
{
    lv_obj_t *btn = lv_list_add_button(list, icon, text);
    lv_obj_add_style(btn, &styles.row, LV_PART_MAIN);
    lv_obj_add_style(btn, &styles.pressed, LV_STATE_PRESSED);
    const uint32_t count = lv_obj_get_child_count(btn);
    for (uint32_t i = 0; i < count; ++i) {
        lv_obj_t *child = lv_obj_get_child(btn, i);
        if (lv_obj_has_class(child, &lv_label_class)) {
            lv_label_set_long_mode(child, LV_LABEL_LONG_MODE_DOTS);
            lv_obj_set_flex_grow(child, 1);
        }
    }
    lv_obj_t *arrow_img = lv_image_create(btn);
    lv_image_set_src(arrow_img, arrow);
    for (uint32_t i = 0; i < lv_obj_get_child_count(btn); ++i) {
        lv_obj_remove_flag(lv_obj_get_child(btn, i), LV_OBJ_FLAG_CLICKABLE);
    }
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);
    return btn;
}

// A row with a name on the left and a value on the right. Returns the value label.
inline lv_obj_t *add_info_row(lv_obj_t *list, const char *name, const char *value, Styles &styles)
{
    lv_obj_t *row = lv_list_add_button(list, nullptr, nullptr);
    lv_obj_add_style(row, &styles.row, LV_PART_MAIN);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *name_label = lv_label_create(row);
    lv_label_set_text(name_label, name);
    lv_label_set_long_mode(name_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_flex_grow(name_label, 1);
    lv_obj_set_style_text_font(name_label, &lv_font_montserrat_22, LV_PART_MAIN);
    lv_obj_set_style_text_color(name_label, lv_color_hex(COLOR_PRIMARY_TEXT), LV_PART_MAIN);

    lv_obj_t *value_label = lv_label_create(row);
    lv_label_set_text(value_label, value);
    lv_label_set_long_mode(value_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(value_label, lv_pct(56));
    lv_obj_set_style_text_align(value_label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_text_font(value_label, &lv_font_montserrat_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(value_label, lv_color_hex(COLOR_SECONDARY_TEXT), LV_PART_MAIN);
    return value_label;
}

// A row with a name, a hint under it and a switch. Returns the switch.
inline lv_obj_t *add_switch_row(
    lv_obj_t *list, const char *name, const char *hint, bool on, Styles &styles, lv_event_cb_t cb)
{
    lv_obj_t *row = lv_obj_create(list);
    lv_obj_add_style(row, &styles.row, LV_PART_MAIN);
    lv_obj_set_size(row, lv_pct(100), TWO_LINE_ROW_HEIGHT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *text = lv_obj_create(row);
    lv_obj_remove_style_all(text);
    lv_obj_set_height(text, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(text, 1);
    lv_obj_set_flex_flow(text, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(text, 4, LV_PART_MAIN);
    lv_obj_clear_flag(text, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *name_label = lv_label_create(text);
    lv_label_set_text(name_label, name);
    lv_obj_set_style_text_font(name_label, &lv_font_montserrat_24, LV_PART_MAIN);
    lv_obj_set_style_text_color(name_label, lv_color_hex(COLOR_PRIMARY_TEXT), LV_PART_MAIN);

    lv_obj_t *hint_label = lv_label_create(text);
    lv_label_set_text(hint_label, hint);
    lv_label_set_long_mode(hint_label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(hint_label, lv_pct(100));
    lv_obj_set_style_text_font(hint_label, &lv_font_montserrat_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(hint_label, lv_color_hex(COLOR_SECONDARY_TEXT), LV_PART_MAIN);

    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_set_size(sw, 72, 40);
    lv_obj_set_style_bg_color(sw, lv_color_hex(COLOR_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sw, lv_color_hex(COLOR_ACCENT),
                              (lv_style_selector_t)LV_PART_INDICATOR | (lv_style_selector_t)LV_STATE_CHECKED);
    lv_obj_set_ext_click_area(sw, 12);
    if (on) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, nullptr);
    return sw;
}

// A column of rows inside the list that a page can empty and fill again.
inline lv_obj_t *add_box(lv_obj_t *list)
{
    lv_obj_t *box = lv_obj_create(list);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(box, 6, LV_PART_MAIN);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    return box;
}

// A plain row of the list style (flex row, centered), not clickable.
inline lv_obj_t *add_plain_row(lv_obj_t *parent, Styles &styles)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_add_style(row, &styles.row, LV_PART_MAIN);
    lv_obj_set_width(row, lv_pct(100));
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    return row;
}

inline lv_obj_t *add_row_label(lv_obj_t *row, const char *text, const lv_font_t *font, uint32_t color, bool grow)
{
    lv_obj_t *label = lv_label_create(row);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
    if (grow) {
        lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(label, 1);
        lv_obj_set_flex_grow(label, 1);
    }
    return label;
}

// A full width row that runs cb on a tap: a symbol, a name, and a value at the right. Returns the value label.
inline lv_obj_t *add_action_row(
    lv_obj_t *parent, const char *symbol, const char *text, Styles &styles, lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *row = add_plain_row(parent, styles);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_style(row, &styles.pressed, LV_STATE_PRESSED);
    lv_obj_t *icon = add_row_label(row, symbol, &lv_font_montserrat_26, COLOR_ACCENT, false);
    lv_obj_set_width(icon, 32);
    add_row_label(row, text, &lv_font_montserrat_26, COLOR_PRIMARY_TEXT, true);
    lv_obj_t *value = add_row_label(row, "", &lv_font_montserrat_20, COLOR_SECONDARY_TEXT, false);
    lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, user_data);
    return value;
}

// A network in the scan list, as the original WLAN page draws it (the name, then its signal icon at the
// right), with a lock for a secured network, a hint ("Saved"), and the original's check mark for the network
// in use.
inline lv_obj_t *add_network_row(
    lv_obj_t *parent, const char *ssid, bool secured, const char *hint, bool current, const void *lock_icon,
    const void *signal_icon, Styles &styles, lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *row = add_plain_row(parent, styles);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_style(row, &styles.pressed, LV_STATE_PRESSED);
    add_row_label(row, ssid, &lv_font_montserrat_26, current ? COLOR_ACCENT : COLOR_PRIMARY_TEXT, true);
    if (current) {
        add_row_label(row, LV_SYMBOL_OK, &lv_font_montserrat_26, COLOR_ACCENT, false);
    } else if ((hint != nullptr) && (hint[0] != '\0')) {
        add_row_label(row, hint, &lv_font_montserrat_18, COLOR_SECONDARY_TEXT, false);
    }
    if (secured) {
        lv_obj_t *lock = lv_image_create(row);
        lv_image_set_src(lock, lock_icon);
    }
    lv_obj_t *signal = lv_image_create(row);
    lv_image_set_src(signal, signal_icon);
    for (uint32_t i = 0; i < lv_obj_get_child_count(row); ++i) {
        lv_obj_remove_flag(lv_obj_get_child(row, i), LV_OBJ_FLAG_CLICKABLE);
    }
    lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, user_data);
    return row;
}

// A saved network: the name, and a Forget button (or a note for the built in network). Returns the
// button's label, or nullptr when there is no button.
inline lv_obj_t *add_saved_row(
    lv_obj_t *parent, const char *ssid, const char *note, Styles &styles, lv_event_cb_t forget_cb, void *user_data)
{
    lv_obj_t *row = add_plain_row(parent, styles);
    add_row_label(row, ssid, &lv_font_montserrat_26, COLOR_PRIMARY_TEXT, true);
    if (forget_cb == nullptr) {
        add_row_label(row, note, &lv_font_montserrat_18, COLOR_SECONDARY_TEXT, false);
        return nullptr;
    }
    lv_obj_t *button = lv_button_create(row);
    lv_obj_set_size(button, 132, 56);
    lv_obj_set_style_radius(button, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(button, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(button, lv_color_hex(COLOR_SURFACE_PRESSED), LV_PART_MAIN);
    lv_obj_set_style_bg_color(button, lv_color_hex(COLOR_BORDER), LV_STATE_PRESSED);
    lv_obj_set_ext_click_area(button, 10);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, "Forget");
    lv_obj_set_style_text_font(label, &lv_font_montserrat_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(COLOR_ERROR), LV_PART_MAIN);
    lv_obj_center(label);
    lv_obj_add_event_cb(button, forget_cb, LV_EVENT_CLICKED, user_data);
    return label;
}

// A wrapping line of text in the list (hidden while empty). Returns the label.
inline lv_obj_t *add_message_row(lv_obj_t *list)
{
    lv_obj_t *label = lv_label_create(list);
    lv_label_set_text(label, "");
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(label, lv_pct(100));
    lv_obj_set_style_pad_hor(label, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(label, 6, LV_PART_MAIN);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(COLOR_SECONDARY_TEXT), LV_PART_MAIN);
    lv_obj_add_flag(label, LV_OBJ_FLAG_HIDDEN);
    return label;
}

// A large button for the password page: accent filled when primary, surface colored otherwise.
inline lv_obj_t *add_page_button(
    lv_obj_t *parent, const char *text, bool primary, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h,
    lv_event_cb_t cb)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_size(button, w, h);
    lv_obj_set_pos(button, x, y);
    lv_obj_set_style_radius(button, 12, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(button, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(button, lv_color_hex(primary ? COLOR_ACCENT : COLOR_SURFACE), LV_PART_MAIN);
    lv_obj_set_style_bg_color(button, lv_color_hex(primary ? 0x0090C0 : COLOR_SURFACE_PRESSED), LV_STATE_PRESSED);
    lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_24, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(primary ? COLOR_BACKGROUND : COLOR_PRIMARY_TEXT), LV_PART_MAIN);
    lv_obj_center(label);
    return button;
}

} // namespace esp_brookesia::apps::settings_ui
