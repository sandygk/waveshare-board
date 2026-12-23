#include <cstdint>
#include "lvgl.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_brookesia.hpp"
#ifdef ESP_UTILS_LOG_TAG
#   undef ESP_UTILS_LOG_TAG
#endif
#define ESP_UTILS_LOG_TAG "BS:Flashlight"
#include "esp_lib_utils.h"
#include "aerials_keys.hpp"
#include "control_panel.hpp"
#include "display_brightness.hpp"
#include "flashlight_logic.hpp"
#include "screen_idle.hpp"
#include "esp_brookesia_app_flashlight.hpp"

#define APP_NAME "Flashlight"

// The launcher icon (112x112): assets/flashlight_icon.svg (Sandy's pick, design 4) made into the C file with
// rsvg-convert -w 112 -h 112 and tools/png_to_lvgl_icon.py, as the Timer and Settings icons.
LV_IMG_DECLARE(esp_brookesia_app_icon_launcher_flashlight_112_112);

using esp_brookesia::apps::aerials::KeyDebounce;
using flashlight::Mode;

namespace esp_brookesia::apps {

namespace {

constexpr uint32_t KEY_POLL_MS = 20;
constexpr uint32_t UI_TICK_MS = flashlight::CYCLE_UPDATE_MS;
constexpr gpio_num_t KEY_GPIO[3] = {GPIO_NUM_0, GPIO_NUM_16, GPIO_NUM_18};

struct State {
    flashlight::Light light;
    lv_obj_t *screen = nullptr;
    lv_obj_t *bar = nullptr;       // the track; its child is the fill
    lv_obj_t *bar_fill = nullptr;
    lv_timer_t *keys_timer = nullptr;
    lv_timer_t *ui_timer = nullptr;
    KeyDebounce debounce[3];
    bool key_down[3] = {};
    bool keys_started = false;
    uint32_t mode_start_ms = 0;    // when the mode began, for the cycling colors
    uint32_t color_ms = 0;         // when the color was last set
    uint16_t color565 = 0;
    bool color_set = false;
    uint32_t bar_shown_ms = 0;     // when the bar was last shown at full
    bool bar_visible = false;
};

State s;

uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void set_color(uint32_t now, bool force)
{
    uint32_t rgb = flashlight::color_at(s.light.mode(), now - s.mode_start_ms);
    uint16_t c565 = flashlight::rgb565(rgb);
    if (!force && s.color_set && (c565 == s.color565)) {
        return;
    }
    lv_obj_set_style_bg_color(s.screen, lv_color_hex(rgb), 0);
    s.color565 = c565;
    s.color_set = true;
    s.color_ms = now;
}

void show_bar(uint32_t now)
{
    lv_obj_set_width(s.bar_fill, flashlight::bar_fill_px(s.light.level()));
    lv_obj_set_style_opa(s.bar, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s.bar, LV_OBJ_FLAG_HIDDEN);
    s.bar_shown_ms = now;
    s.bar_visible = true;
}

void build_ui(lv_obj_t *screen)
{
    s.screen = screen;
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    s.color_set = false;
    set_color(now_ms(), true);

    s.bar = lv_obj_create(screen);
    lv_obj_remove_style_all(s.bar);
    lv_obj_set_size(s.bar, flashlight::BAR_WIDTH, flashlight::BAR_HEIGHT);
    lv_obj_align(s.bar, LV_ALIGN_BOTTOM_MID, 0, -flashlight::BAR_BOTTOM_MARGIN);
    lv_obj_set_style_radius(s.bar, flashlight::BAR_HEIGHT / 2, 0);
    lv_obj_set_style_bg_color(s.bar, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s.bar, LV_OPA_20, 0);
    lv_obj_remove_flag(s.bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s.bar, LV_OBJ_FLAG_CLICKABLE);

    s.bar_fill = lv_obj_create(s.bar);
    lv_obj_remove_style_all(s.bar_fill);
    lv_obj_set_size(s.bar_fill, flashlight::bar_fill_px(s.light.level()), flashlight::BAR_HEIGHT);
    lv_obj_align(s.bar_fill, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_radius(s.bar_fill, flashlight::BAR_HEIGHT / 2, 0);
    lv_obj_set_style_bg_color(s.bar_fill, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s.bar_fill, LV_OPA_60, 0);
    lv_obj_remove_flag(s.bar_fill, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_add_flag(s.bar, LV_OBJ_FLAG_HIDDEN);
    s.bar_visible = false;
}

void apply_level(int level)
{
    display_brightness_set(level);
}

// The control panel's brightness slider moves the light's own level while the light is on (50 to 100 %, not
// saved: the user's level comes back when the light goes off).
int panel_get(void)
{
    return s.light.level();
}

void panel_set(int percent)
{
    apply_level(s.light.set(percent));
    show_bar(now_ms());
}

const ControlPanelBrightness PANEL_LIGHT = {flashlight::MIN_PERCENT, flashlight::MAX_PERCENT, panel_get, panel_set};

void on_key(int i)
{
    uint32_t now = now_ms();
    if (i == 0) {
        apply_level(s.light.lower());
        ESP_UTILS_LOGI("First: %d %%", s.light.level());
        show_bar(now);
    } else if (i == 2) {
        apply_level(s.light.raise());
        ESP_UTILS_LOGI("Last: %d %%", s.light.level());
        show_bar(now);
    } else {
        Mode m = s.light.next();
        s.mode_start_ms = now;
        set_color(now, true);
        ESP_UTILS_LOGI("Middle: %s", flashlight::mode_name(m));
    }
}

void keys_cb(lv_timer_t *t)
{
    (void)t;
    if (!s.keys_started) {
        gpio_config_t cfg = {};
        cfg.pin_bit_mask = (1ULL << GPIO_NUM_0) | (1ULL << GPIO_NUM_16) | (1ULL << GPIO_NUM_18);
        cfg.mode = GPIO_MODE_INPUT;
        cfg.pull_up_en = GPIO_PULLUP_ENABLE;
        cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
        cfg.intr_type = GPIO_INTR_DISABLE;
        if (gpio_config(&cfg) != ESP_OK) {
            return;
        }
        // The level each key has now counts as released (the power key's resting level depends on the board).
        for (int i = 0; i < 3; i++) {
            s.debounce[i].start(gpio_get_level(KEY_GPIO[i]));
            s.key_down[i] = false;
        }
        s.keys_started = true;
        return;
    }
    for (int i = 0; i < 3; i++) {
        s.debounce[i].update(gpio_get_level(KEY_GPIO[i]));
        // The key that turned the screen or the board on reads as up until it is released (screen_idle).
        bool down = screen_idle_key_level((int)KEY_GPIO[i], s.debounce[i].pressed());
        if (down == s.key_down[i]) {
            continue;
        }
        s.key_down[i] = down;
        if (down) {
            on_key(i);
        }
    }
}

void ui_cb(lv_timer_t *t)
{
    (void)t;
    uint32_t now = now_ms();
    if (flashlight::cycles(s.light.mode()) && ((now - s.color_ms) >= flashlight::CYCLE_UPDATE_MS)) {
        set_color(now, false);
    }
    if (s.bar_visible) {
        uint8_t opa = flashlight::bar_opa(now - s.bar_shown_ms);
        if (opa == 0) {
            lv_obj_add_flag(s.bar, LV_OBJ_FLAG_HIDDEN);
            s.bar_visible = false;
        } else {
            lv_obj_set_style_opa(s.bar, opa, 0);
        }
    }
}

void delete_timers(void)
{
    if (s.keys_timer != nullptr) {
        lv_timer_delete(s.keys_timer);
        s.keys_timer = nullptr;
    }
    if (s.ui_timer != nullptr) {
        lv_timer_delete(s.ui_timer);
        s.ui_timer = nullptr;
    }
}

void light_off(void)
{
    int level = s.light.leave();
    if (level >= 0) {
        apply_level(level);
        ESP_UTILS_LOGI("Off, brightness back to %d %%", level);
    }
}

} // namespace

Flashlight *Flashlight::_instance = nullptr;

Flashlight *Flashlight::requestInstance(bool use_status_bar, bool use_navigation_bar)
{
    if (_instance == nullptr) {
        _instance = new Flashlight(use_status_bar, use_navigation_bar);
    }
    return _instance;
}

Flashlight::Flashlight(bool use_status_bar, bool use_navigation_bar):
    App(APP_NAME, &esp_brookesia_app_icon_launcher_flashlight_112_112, true, use_status_bar, use_navigation_bar)
{
}

Flashlight::~Flashlight()
{
}

bool Flashlight::run(void)
{
    int user = display_brightness_get();
    apply_level(s.light.open(user));
    s.mode_start_ms = now_ms();
    build_ui(lv_screen_active());
    s.keys_started = false;
    s.keys_timer = lv_timer_create(keys_cb, KEY_POLL_MS, nullptr);
    s.ui_timer = lv_timer_create(ui_cb, UI_TICK_MS, nullptr);
    control_panel_set_brightness(&PANEL_LIGHT);
    ESP_UTILS_LOGI("Open: %s at %d %% (yours is %d %%)", flashlight::mode_name(s.light.mode()), s.light.level(), user);
    return true;
}

bool Flashlight::back(void)
{
    ESP_UTILS_CHECK_FALSE_RETURN(notifyCoreClosed(), false, "Notify core closed failed");
    return true;
}

bool Flashlight::close(void)
{
    control_panel_set_brightness(nullptr);
    delete_timers();
    light_off();
    s.screen = nullptr;
    s.bar = nullptr;
    s.bar_fill = nullptr;
    return true;
}

bool Flashlight::pause(void)
{
    if (s.keys_timer != nullptr) {
        lv_timer_pause(s.keys_timer);
    }
    if (s.ui_timer != nullptr) {
        lv_timer_pause(s.ui_timer);
    }
    control_panel_set_brightness(nullptr);
    light_off();
    return true;
}

bool Flashlight::resume(void)
{
    apply_level(s.light.resume(display_brightness_get()));
    control_panel_set_brightness(&PANEL_LIGHT);
    s.keys_started = false;
    if (s.keys_timer != nullptr) {
        lv_timer_resume(s.keys_timer);
    }
    if (s.ui_timer != nullptr) {
        lv_timer_resume(s.ui_timer);
    }
    return true;
}

ESP_UTILS_REGISTER_PLUGIN_WITH_CONSTRUCTOR(systems::base::App, Flashlight, APP_NAME, []()
{
    return std::shared_ptr<Flashlight>(Flashlight::requestInstance(), [](Flashlight * p) {});
})

} // namespace esp_brookesia::apps
