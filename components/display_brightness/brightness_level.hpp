#pragma once

#include <cstdint>

// The screen brightness in percent, as the Settings app shows it and NVS keeps it (display/bright).
namespace brightness_level {

// The lowest level the slider and a saved value can reach, so the AMOLED never goes black and stays usable.
constexpr int MIN_PERCENT = 20;
constexpr int MAX_PERCENT = 100;
// No saved value yet: full brightness, as the board started before the setting existed.
constexpr int DEFAULT_PERCENT = 100;

inline int clamp(int percent)
{
    if (percent < MIN_PERCENT) {
        return MIN_PERCENT;
    }
    if (percent > MAX_PERCENT) {
        return MAX_PERCENT;
    }
    return percent;
}

// The level to apply for a value read from NVS (anything out of range is pulled back inside it).
inline int from_saved(uint8_t saved)
{
    return clamp(saved);
}

// The level the panel gets: the setting, or 0 while the screen is off on its own (screen_idle). The
// setting itself never changes with it, so turning the screen on restores it exactly and nothing new is saved.
inline int panel_percent(int setting, bool screen_off)
{
    return screen_off ? 0 : clamp(setting);
}

} // namespace brightness_level
