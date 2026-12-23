#include "system_volume.hpp"
#include <atomic>
#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "settings_store.hpp"
#include "volume_level.hpp"

namespace {

const char *TAG = "Volume";
constexpr const char *NVS_NAMESPACE = "audio";
constexpr const char *NVS_KEY_VOLUME = "volume";

std::atomic<int> s_percent{volume_level::DEFAULT_PERCENT};
std::atomic<bool> s_muted{false};
// Bumped on every change, so an audio task sees it with one read.
std::atomic<uint32_t> s_seq{0};

} // namespace

void system_volume_load(void)
{
    int percent = volume_level::from_saved(
                      settings_get_u8(NVS_NAMESPACE, NVS_KEY_VOLUME, volume_level::DEFAULT_PERCENT));
    s_percent.store(percent);
    s_seq.fetch_add(1);
    ESP_LOGI(TAG, "System volume %d %%", percent);
}

int system_volume_get(void)
{
    return s_percent.load();
}

void system_volume_set(int percent)
{
    int v = volume_level::clamp(percent);
    if (s_percent.exchange(v) != v) {
        s_seq.fetch_add(1);
    }
}

void system_volume_set_muted(bool muted)
{
    if (s_muted.exchange(muted) != muted) {
        s_seq.fetch_add(1);
        ESP_LOGI(TAG, "Sound %s (system volume %d %%)", muted ? "muted while the screen is off" : "back",
                 s_percent.load());
    }
}

bool system_volume_muted(void)
{
    return s_muted.load();
}

void system_volume_save(void)
{
    settings_save_u8_later(NVS_NAMESPACE, NVS_KEY_VOLUME, (uint8_t)s_percent.load());
    ESP_LOGI(TAG, "System volume %d %% saved", s_percent.load());
}

int system_volume_apply(esp_codec_dev_handle_t dev, int app_level, uint32_t *seen)
{
    uint32_t seq = s_seq.load();
    int system = volume_level::effective_percent(s_percent.load(), s_muted.load());
    int level = volume_level::codec_volume(app_level, system);
    if ((dev == nullptr) || (seen == nullptr) || (*seen == seq)) {
        return level;
    }
    bool first = (*seen == SYSTEM_VOLUME_NOT_SENT);
    *seen = seq;
    bool on = volume_level::speaker_on(system);
    esp_codec_dev_set_out_vol(dev, level);
    esp_codec_dev_set_out_mute(dev, !on);
    // esp_codec_dev_open turned the amplifier on; at 0 % it goes off, and back on above it.
    gpio_set_level(BSP_POWER_AMP_IO, on ? 1 : 0);
    if (first || !on) {
        ESP_LOGI(TAG, "Codec at %d (app level %d, system %d %%), speaker %s", level, app_level, system, on ? "on" : "off");
    }
    return level;
}
