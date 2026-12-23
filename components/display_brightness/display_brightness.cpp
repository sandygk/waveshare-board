#include "display_brightness.hpp"
#include <atomic>
#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "brightness_level.hpp"
#include "settings_store.hpp"

namespace {

const char *TAG = "Brightness";
constexpr const char *NVS_NAMESPACE = "display";
constexpr const char *NVS_KEY_BRIGHT = "bright";

// The level set in Settings; the screen off wish (screen_idle); the level the panel has (-1: unknown).
std::atomic<int> s_percent{brightness_level::DEFAULT_PERCENT};
std::atomic<bool> s_off{false};
std::atomic<int> s_panel{-1};

esp_err_t send_pending(void)
{
    int want = brightness_level::panel_percent(s_percent.load(), s_off.load());
    if (want == s_panel.load()) {
        return ESP_OK;
    }
    esp_err_t ret = bsp_display_brightness_set(want);
    if (ret == ESP_OK) {
        s_panel.store(want);
    }
    return ret;
}

esp_err_t apply(int percent)
{
    s_percent.store(brightness_level::clamp(percent));
    return send_pending();
}

} // namespace

esp_err_t display_brightness_apply_saved(void)
{
    int percent = brightness_level::from_saved(
                      settings_get_u8(NVS_NAMESPACE, NVS_KEY_BRIGHT, brightness_level::DEFAULT_PERCENT));
    ESP_LOGI(TAG, "Brightness %d %%", percent);
    return apply(percent);
}

void display_brightness_set(int percent)
{
    apply(percent);
}

void display_brightness_set_later(int percent)
{
    s_percent.store(brightness_level::clamp(percent));
}

void display_brightness_save(void)
{
    settings_save_u8_later(NVS_NAMESPACE, NVS_KEY_BRIGHT, (uint8_t)s_percent.load());
}

int display_brightness_get(void)
{
    return s_percent.load();
}

void display_brightness_set_screen_off(bool off)
{
    s_off.store(off);
}

bool display_brightness_screen_off(void)
{
    return s_off.load();
}

void display_brightness_apply_pending(void)
{
    send_pending();
}
