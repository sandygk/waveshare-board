#pragma once

#include <cmath>
#include <cstdint>
#include "brightness_level.hpp"

// The Flashlight's rules, host tested (test/host/test_flashlight.cpp): its own brightness while it is open
// and the user's level back after, the light's modes and their colors, and the brightness bar.
namespace flashlight {

// The light's brightness: 100 % at each open, 50 % to 100 % in 10 % steps (First lowers, Last raises).
constexpr int START_PERCENT = 100;
constexpr int MIN_PERCENT = 50;
constexpr int MAX_PERCENT = 100;
constexpr int STEP_PERCENT = 10;

inline int clamp_light(int percent)
{
    if (percent < MIN_PERCENT) {
        return MIN_PERCENT;
    }
    if (percent > MAX_PERCENT) {
        return MAX_PERCENT;
    }
    return percent;
}

// Middle goes to the next mode, and after the last one back to White.
enum class Mode : uint8_t { WHITE, WARM, BLUE_AQUA, PURPLE_PINK };
constexpr int MODE_COUNT = 4;

inline Mode next_mode(Mode mode)
{
    return (Mode)(((int)mode + 1) % MODE_COUNT);
}

inline const char *mode_name(Mode mode)
{
    switch (mode) {
    case Mode::WHITE: return "White";
    case Mode::WARM: return "Warm light";
    case Mode::BLUE_AQUA: return "Blue and aqua";
    case Mode::PURPLE_PINK: return "Purple and pink";
    }
    return "?";
}

constexpr uint32_t WHITE_RGB = 0xFFFFFF;
constexpr uint32_t WARM_RGB = 0xFFE68A;
constexpr uint32_t BLUE_RGB = 0x2D5DEB;
constexpr uint32_t AQUA_RGB = 0x14B4CC;
constexpr uint32_t PURPLE_RGB = 0x7C3AED;
constexpr uint32_t PINK_RGB = 0xB955DD;
// One loop of a cycling mode: from its first color to the second (half the loop) and back (Sandy, 2026-12-03).
constexpr uint32_t CYCLE_MS = 10000;
// How often the cycling color is worked out again (each change is a full screen fill): about 30 a second.
constexpr uint32_t CYCLE_UPDATE_MS = 33;
// Softness: each half loop eases with 30 % of a sine ease and 70 % of smootherstep, so it lingers at each color.
constexpr float SINE_SHARE = 0.3f;
constexpr float SMOOTHERSTEP_SHARE = 0.7f;

// a + (b - a) * f per channel, f from 0 to 1, rounded.
inline uint32_t blend_rgb(uint32_t a, uint32_t b, float f)
{
    uint32_t out = 0;
    for (int shift = 16; shift >= 0; shift -= 8) {
        float ca = (float)((a >> shift) & 0xFF);
        float cb = (float)((b >> shift) & 0xFF);
        int c = (int)std::lround(ca + (cb - ca) * f);
        c = (c < 0) ? 0 : ((c > 255) ? 255 : c);
        out |= (uint32_t)c << shift;
    }
    return out;
}

// The ease of one half loop, x and the result from 0 to 1.
inline float half_ease(float x)
{
    x = (x < 0.0f) ? 0.0f : ((x > 1.0f) ? 1.0f : x);
    float sine = 0.5f - 0.5f * std::cos(3.14159265f * x);
    float smoother = x * x * x * (x * (6.0f * x - 15.0f) + 10.0f);
    return SINE_SHARE * sine + SMOOTHERSTEP_SHARE * smoother;
}

// How far into the second color the cycle is at t_ms since the mode began: 0 at the start of a loop, 1
// halfway, back to 0 at the end.
inline float cycle_mix(uint32_t t_ms)
{
    uint32_t half = CYCLE_MS / 2;
    uint32_t in_loop = t_ms % CYCLE_MS;
    if (in_loop < half) {
        return half_ease((float)in_loop / (float)half);
    }
    return 1.0f - half_ease((float)(in_loop - half) / (float)half);
}

// The screen's color, 0xRRGGBB, t_ms after the mode began.
inline uint32_t color_at(Mode mode, uint32_t t_ms)
{
    switch (mode) {
    case Mode::WHITE: return WHITE_RGB;
    case Mode::WARM: return WARM_RGB;
    case Mode::BLUE_AQUA: return blend_rgb(BLUE_RGB, AQUA_RGB, cycle_mix(t_ms));
    case Mode::PURPLE_PINK: return blend_rgb(PURPLE_RGB, PINK_RGB, cycle_mix(t_ms));
    }
    return WHITE_RGB;
}

inline bool cycles(Mode mode)
{
    return (mode == Mode::BLUE_AQUA) || (mode == Mode::PURPLE_PINK);
}

// The panel's color, as the screen gets redrawn only when this changes.
inline uint16_t rgb565(uint32_t rgb)
{
    return (uint16_t)((((rgb >> 19) & 0x1F) << 11) | (((rgb >> 10) & 0x3F) << 5) | ((rgb >> 3) & 0x1F));
}

// The brightness bar: a thin track at the bottom, 32 px in from the edge as new screens keep, filled for the
// light's level (50 % shows one step of six, 100 % the whole track). It shows at full for BAR_SHOW_MS after a
// change, then fades out over BAR_FADE_MS.
constexpr int BAR_WIDTH = 160;
constexpr int BAR_HEIGHT = 6;
constexpr int BAR_BOTTOM_MARGIN = 32;
constexpr uint32_t BAR_SHOW_MS = 1000;
constexpr uint32_t BAR_FADE_MS = 300;

inline int bar_fill_px(int percent)
{
    int steps = (MAX_PERCENT - MIN_PERCENT) / STEP_PERCENT + 1;
    int step = (clamp_light(percent) - MIN_PERCENT) / STEP_PERCENT + 1;
    return BAR_WIDTH * step / steps;
}

// 255 (shown) to 0 (gone), since_ms after the last change.
inline uint8_t bar_opa(uint32_t since_ms)
{
    if (since_ms <= BAR_SHOW_MS) {
        return 255;
    }
    uint32_t fade = since_ms - BAR_SHOW_MS;
    if (fade >= BAR_FADE_MS) {
        return 0;
    }
    return (uint8_t)(255 - (255 * fade) / BAR_FADE_MS);
}

// One stay in the app. The user's own level (set in Settings) is remembered once when the light comes on and
// given back when it leaves the screen; the light's levels are only sent to the panel, never saved, so NVS
// keeps the user's level whatever happens while the light is on.
class Light {
public:
    // run: White at 100 %. Returns the level to set.
    int open(int user_percent)
    {
        remember(user_percent);
        _level = START_PERCENT;
        _mode = Mode::WHITE;
        return _level;
    }

    // resume after a pause: the same level and mode as before. Returns the level to set.
    int resume(int user_percent)
    {
        remember(user_percent);
        return _level;
    }

    // pause or close: the user's level to set back, or -1 when the light was not on (the close right after a
    // pause), so nothing is set twice.
    int leave(void)
    {
        if (!_on) {
            return -1;
        }
        _on = false;
        return _user;
    }

    // First and Last: the new level (clamped at the ends).
    int lower(void)
    {
        _level = clamp_light(_level - STEP_PERCENT);
        return _level;
    }

    int raise(void)
    {
        _level = clamp_light(_level + STEP_PERCENT);
        return _level;
    }

    // The control panel's brightness slider while the light is on: any level from 50 to 100 % (clamped), not only
    // the 10 % steps of the keys. Returns the level to set.
    int set(int percent)
    {
        _level = clamp_light(percent);
        return _level;
    }

    // Middle: the next mode.
    Mode next(void)
    {
        _mode = next_mode(_mode);
        return _mode;
    }

    bool on(void) const
    {
        return _on;
    }

    int level(void) const
    {
        return _level;
    }

    Mode mode(void) const
    {
        return _mode;
    }

private:
    // Only when the light is not on yet, so the light's own level is never taken as the user's.
    void remember(int user_percent)
    {
        if (!_on) {
            _user = brightness_level::clamp(user_percent);
            _on = true;
        }
    }

    bool _on = false;
    int _user = brightness_level::DEFAULT_PERCENT;
    int _level = START_PERCENT;
    Mode _mode = Mode::WHITE;
};

} // namespace flashlight
