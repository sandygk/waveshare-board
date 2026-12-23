#pragma once

#include <cmath>
#include <cstdint>
#include "panel_gesture.hpp"

// What the control panel's sliders set, and when it is saved. Host tested (test/host/test_control_panel.cpp).
namespace control_panel {

// The brightness slider's range. The system brightness (Settings' slider): 20 to 100 %, saved on release. The
// Flashlight registers its own light: 50 to 100 %, never saved. The track always spans 0 to 100 % (its fill matches
// the label); the range only stops the value at its ends.
struct BrightnessRange {
    int min_percent = 20;
    int max_percent = 100;
    bool saves = true;
};

// What a slider touch asks the glue to do.
struct LevelAct {
    bool set_volume = false;
    bool save_volume = false;
    bool set_brightness = false;
    bool save_brightness = false;
};

// The values the sheet shows and sets, from the moment it shows until it closes.
class Levels {
public:
    // The sheet starts to show: the values as they are now.
    void begin(int volume_percent, int brightness_percent, const BrightnessRange &range)
    {
        _range = range;
        _volume = clamp(volume_percent, 0, 100);
        _brightness = clamp(brightness_percent, range.min_percent, range.max_percent);
        _volume_changed = false;
        _brightness_changed = false;
    }

    // A slider touch (panel_gesture.hpp): the value follows the finger live, and its release saves a value that
    // changed during the touch (the volume always, the brightness when the range saves).
    LevelAct apply(const TouchOut &t)
    {
        LevelAct act;
        if (t.slider == Slider::VOLUME) {
            if (t.moved) {
                int v = (int)std::lround(t.fraction * 100.0f);
                if (v != _volume) {
                    _volume = v;
                    _volume_changed = true;
                    act.set_volume = true;
                }
            }
            if (t.released) {
                act.save_volume = _volume_changed;
                _volume_changed = false;
            }
        } else if (t.slider == Slider::BRIGHTNESS) {
            if (t.moved) {
                // The bar reads like its label: the finger's share of the track is the brightness in percent,
                // held inside the range (the system floor of 20 %, the Flashlight's 50 %).
                int v = clamp((int)std::lround(t.fraction * 100.0f), _range.min_percent, _range.max_percent);
                if (v != _brightness) {
                    _brightness = v;
                    _brightness_changed = true;
                    act.set_brightness = true;
                }
            }
            if (t.released) {
                act.save_brightness = _brightness_changed && _range.saves;
                _brightness_changed = false;
            }
        }
        return act;
    }

    int volume() const
    {
        return _volume;
    }

    int brightness() const
    {
        return _brightness;
    }

    // How far along its track the brightness is, 0 to 1000: the same share as the percent its label shows (an 80 %
    // label is a bar 80 % full), so the bar and the label always read the same.
    int brightness_fill() const
    {
        return _brightness * 10;
    }

private:
    static int clamp(int v, int lo, int hi)
    {
        return (v < lo) ? lo : ((v > hi) ? hi : v);
    }

    BrightnessRange _range;
    int _volume = 100;
    int _brightness = 100;
    bool _volume_changed = false;
    bool _brightness_changed = false;
};

// How much of the app shows under the sheet (0..32 of its brightness): all of it while closed and while the sheet is
// no further down than its round corners (DIM_FROM rows), then one step darker every (SHEET_H - DIM_FROM) / DIM_STEPS
// rows (about 12) down to half (KEEP_OPEN, the level Sandy picked on 2026-12-06) once fully open, and the same steps
// back as it goes up (Sandy, 2026-12-06: "Can the overlay darken as we move it down?"). The whole screen under the
// sheet goes to each level, in a tick or two (panel_plan.hpp); the rows come from the copy of the screen LVGL last
// sent (main/lcd_flush.cpp), not from LVGL drawing the app again. Before, the dim came down with the sheet as a band
// (rows below the band at full brightness), and before that it went to half at once in the first frame.
constexpr int KEEP_OPEN = 16;
constexpr int DIM_STEPS = 32 - KEEP_OPEN;
constexpr int DIM_FROM = 32;
inline int keep_for_edge(int edge)
{
    if (edge <= DIM_FROM) {
        return 32;
    }
    if (edge >= SHEET_H) {
        return KEEP_OPEN;
    }
    int span = SHEET_H - DIM_FROM;
    return 32 - ((edge - DIM_FROM) * DIM_STEPS + span / 2) / span;
}

// An app's clock that stands still while the panel is on screen (Poker's waits and animations), so the app picks up
// where it was when the sheet goes away instead of jumping ahead by the time it was open.
class PauseClock {
public:
    uint32_t now(uint32_t real_ms, bool paused)
    {
        if (paused) {
            if (!_paused) {
                _paused = true;
                _paused_at = real_ms;
            }
            return _paused_at - _offset;
        }
        if (_paused) {
            _paused = false;
            _offset += real_ms - _paused_at;
        }
        return real_ms - _offset;
    }

private:
    bool _paused = false;
    uint32_t _paused_at = 0;
    uint32_t _offset = 0;
};

} // namespace control_panel
