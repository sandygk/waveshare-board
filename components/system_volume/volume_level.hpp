#pragma once

#include <cmath>
#include <cstdint>

// The system volume: one level from 0 to 100 % for every app that makes a sound, set from the control panel
// (components/control_panel) and kept in NVS (audio/volume). Each app keeps its own codec level as its 100 %
// (Orbit Duet's CODEC_VOLUME 90, the Timer chime's VOLUME 70), and the system level takes it down from there:
// every 2 % below 100 takes 1 off the codec level. 0 % is silent: the speaker amplifier goes off. Host tested
// (test/host/test_control_panel.cpp).
namespace volume_level {

constexpr int MIN_PERCENT = 0;
constexpr int MAX_PERCENT = 100;
// No saved value yet: every app as loud as it was before the system volume existed.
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

// The level for a value read from NVS.
inline int from_saved(uint8_t saved)
{
    return clamp(saved);
}

// True while the speaker amplifier should be on.
inline bool speaker_on(int system_percent)
{
    return clamp(system_percent) > 0;
}

// The level the codec gets: 0 while the board mutes every sound (the screen is off on its own, screen_idle), the
// system level otherwise. The system level itself stays as set, so the slider and NVS never see the mute.
inline int effective_percent(int system_percent, bool muted)
{
    return muted ? 0 : clamp(system_percent);
}

// The codec output (esp_codec_dev's 0..100) for an app whose own level is app_level, at the system level:
// app_level minus (100 minus system) times 0.5, rounded, never below 0. 0 at 0 % (and the amplifier is off).
inline int codec_volume(int app_level, int system_percent)
{
    int system = clamp(system_percent);
    if (system == 0) {
        return 0;
    }
    int v = (int)std::lround((double)app_level - (double)(MAX_PERCENT - system) * 0.5);
    if (v < 0) {
        return 0;
    }
    return (v > 100) ? 100 : v;
}

} // namespace volume_level
