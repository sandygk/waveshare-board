#pragma once

#include <cstdint>

namespace esp_brookesia::apps::aerials {

// One physical key read by polling. The level the key has when polling starts counts as released, so a
// key works whichever way it is wired (the power key's level on GPIO16 is not known yet). A change counts
// once it holds for STABLE_SAMPLES polls in a row.
class KeyDebounce {
public:
    static constexpr int STABLE_SAMPLES = 2;

    void start(int idle_level)
    {
        _idle = idle_level;
        _pressed = false;
        _count = 0;
    }

    // Feeds one sample. Returns true once per press, when the press becomes stable.
    bool update(int level)
    {
        bool down = (level != _idle);
        if (down == _pressed) {
            _count = 0;
            return false;
        }
        if (++_count < STABLE_SAMPLES) {
            return false;
        }
        _count = 0;
        _pressed = down;
        return down;
    }

    bool pressed() const
    {
        return _pressed;
    }

private:
    int _idle = 1;
    bool _pressed = false;
    int _count = 0;
};

// First and Last pressed together are a chord (Aerials and the Timer: favorites only or all videos). The two
// must go down within CHORD_MS of each other. A single press of either waits CHORD_MS for the other before it
// counts (or counts as soon as it comes up, if sooner), so a press meant as the chord never also moves a
// video or a minute. After a chord neither key acts until both are up. Feed it the debounced levels each poll;
// first() and last() are the levels each key's own action then sees: down CHORD_MS late, and for a press
// shorter than that, down for exactly one poll as it comes up.
class KeyChord {
public:
    static constexpr uint32_t CHORD_MS = 100;

    void reset()
    {
        *this = KeyChord();
    }

    // Returns true once, when the chord fires.
    bool update(bool first_down, bool last_down, uint32_t now_ms)
    {
        bool in[2] = {first_down, last_down};
        if (_latched) {
            if (!first_down && !last_down) {
                _latched = false;
                _st[0] = _st[1] = St::UP;
            }
            _out[0] = _out[1] = false;
            _raw[0] = first_down;
            _raw[1] = last_down;
            return false;
        }
        bool chord = false;
        for (int k = 0; k < 2; k++) {
            bool rise = in[k] && !_raw[k];
            bool fall = !in[k] && _raw[k];
            switch (_st[k]) {
            case St::UP:
            case St::TAP:
                _st[k] = St::UP;
                if (rise) {
                    if (_st[1 - k] == St::WAIT) {
                        chord = true;
                    } else {
                        _st[k] = St::WAIT;
                        _since[k] = now_ms;
                    }
                }
                break;
            case St::WAIT:
                if (fall) {
                    _st[k] = St::TAP;
                } else if ((uint32_t)(now_ms - _since[k]) >= CHORD_MS) {
                    _st[k] = St::DOWN;
                }
                break;
            case St::DOWN:
                if (fall) {
                    _st[k] = St::UP;
                }
                break;
            }
            _raw[k] = in[k];
        }
        if (chord) {
            _latched = true;
            _st[0] = _st[1] = St::UP;
            _out[0] = _out[1] = false;
            return true;
        }
        for (int k = 0; k < 2; k++) {
            _out[k] = (_st[k] == St::DOWN) || (_st[k] == St::TAP);
        }
        return false;
    }

    bool first() const
    {
        return _out[0];
    }

    bool last() const
    {
        return _out[1];
    }

private:
    enum class St : uint8_t {
        UP,
        WAIT,  // down, waiting CHORD_MS for the other key
        DOWN,  // down and counted
        TAP,   // came up while waiting: down for this one poll
    };

    St _st[2] = {St::UP, St::UP};
    uint32_t _since[2] = {0, 0};
    bool _raw[2] = {false, false};
    bool _out[2] = {false, false};
    bool _latched = false;
};

// The middle key cycles what shows over the video: clock and title, clock only (centered), the analog clock,
// title only, nothing, then clock and title again. analog counts only with the clock on and the title off.
struct DisplayMode {
    bool show_clock;
    bool show_title;
    bool analog = false;
};

inline DisplayMode next_display_mode(DisplayMode now)
{
    if (now.show_clock) {
        if (now.show_title) {
            return DisplayMode{true, false, false};
        }
        return now.analog ? DisplayMode{false, true, false} : DisplayMode{true, false, true};
    }
    return now.show_title ? DisplayMode{false, false, false} : DisplayMode{true, true, false};
}

// The analog setting as saved: on only in the analog mode, so a saved value can not bring it into another one.
inline bool analog_mode(bool show_clock, bool show_title, bool analog)
{
    return show_clock && !show_title && analog;
}

} // namespace esp_brookesia::apps::aerials
