#pragma once

#include <cmath>
#include <cstdint>

// The control panel's touch rule (Sandy's pick, 2026-12-04: option 1, the drop sheet, with no mute button). Host
// tested (test/host/test_control_panel.cpp).
//
// A touch that goes down in the top START_ZONE px, anywhere across, belongs to the panel from its press to its
// release: the app never sees it. Once the finger has moved SLOP px down the sheet follows it (its bottom edge under
// the finger). On release the sheet opens when it is past half its height or the finger flicked down, and slides
// back when the finger flicked up or it is short of half. While the sheet is on screen every touch is the panel's:
// on a slider row a sideways move (or a tap) sets the value, an up or down move drags the sheet, and a touch below
// the sheet closes it on release. Closing from outside: close(true) slides it up (Middle), close(false) takes it
// away at once (home, a rotation, the screen going dark).
namespace control_panel {

constexpr int SCREEN = 480;
constexpr int START_ZONE = 24;
constexpr int SLOP = 12;
constexpr int SHEET_H = 232;
// A flick: the finger's speed over its last FLICK_WINDOW_MS, in px per ms (0.5 is 500 px a second).
constexpr float FLICK_SPEED = 0.5f;
constexpr uint32_t FLICK_WINDOW_MS = 100;
// The slide to open or closed: SETTLE_MS for the sheet's whole height, less for a shorter way, eased out.
constexpr uint32_t SETTLE_MS = 220;
constexpr uint32_t SETTLE_MIN_MS = 60;

// The two sliders, in the sheet's own rows (the sheet's top is the screen's top when it is fully open).
constexpr int TRACK_X = 40;
constexpr int TRACK_W = 400;
constexpr int TRACK_H = 60;
constexpr int VOLUME_Y = 56;
constexpr int BRIGHTNESS_Y = 132;
// A touch counts for a slider this far above and below its track (the gap between the two is split).
constexpr int SLIDER_HIT_PAD = 8;

enum class Slider : int8_t { NONE = -1, VOLUME = 0, BRIGHTNESS = 1 };

inline int slider_top(Slider s)
{
    return (s == Slider::VOLUME) ? VOLUME_Y : BRIGHTNESS_Y;
}

// The slider under a touch at (x, y) on the fully open sheet, or NONE.
inline Slider slider_at(int x, int y)
{
    if ((x < TRACK_X - SLIDER_HIT_PAD) || (x >= TRACK_X + TRACK_W + SLIDER_HIT_PAD)) {
        return Slider::NONE;
    }
    if ((y >= VOLUME_Y - SLIDER_HIT_PAD) && (y < VOLUME_Y + TRACK_H + SLIDER_HIT_PAD)) {
        return Slider::VOLUME;
    }
    if ((y >= BRIGHTNESS_Y - SLIDER_HIT_PAD) && (y < BRIGHTNESS_Y + TRACK_H + SLIDER_HIT_PAD)) {
        return Slider::BRIGHTNESS;
    }
    return Slider::NONE;
}

// Where along a track the finger is, 0 at its left end to 1 at its right end.
inline float track_fraction(int x)
{
    float f = (float)(x - TRACK_X) / (float)TRACK_W;
    return (f < 0.0f) ? 0.0f : ((f > 1.0f) ? 1.0f : f);
}

enum class Phase : uint8_t {
    CLOSED,   // nothing on screen
    PULL,     // a finger went down in the start zone and has not moved SLOP px down yet
    DRAG,     // the sheet follows the finger
    SETTLE,   // the sheet slides to open or closed on its own
    OPEN,     // fully open
};

// What one touch reading did.
struct TouchOut {
    bool taken = false;             // LVGL must see the touch as released (the app never sees it)
    Slider slider = Slider::NONE;   // the slider that moved or was let go
    bool moved = false;             // the slider's finger is at fraction (set it live)
    bool released = false;          // the slider's touch ended (save it)
    float fraction = 0.0f;
};

class Gesture {
public:
    // Poker before its first frame: the start zone does nothing (an open sheet is not affected).
    void set_blocked(bool blocked)
    {
        _blocked = blocked;
    }

    // One touch reading (LVGL's indev read, every ~30 ms while a finger is down). x and y in screen px.
    TouchOut touch(bool pressed, int x, int y, uint32_t now)
    {
        TouchOut out;
        if (!pressed) {
            if (_app_touch) {
                _app_touch = false;
                return out;
            }
            if (!_tracking) {
                return out;
            }
            _tracking = false;
            out.taken = true;
            release(x, y, now, &out);
            _grab = Grab::NONE;
            return out;
        }
        if (_app_touch) {
            return out;  // a touch the app has had from its press stays the app's
        }
        if (!_tracking) {
            if (!down(x, y, now)) {
                _app_touch = true;
                return out;
            }
            _tracking = true;
            out.taken = true;
            return out;
        }
        out.taken = true;
        sample(y, now);
        move(x, y, now, &out);
        return out;
    }

    // Moves the slide on; call it every frame (an LVGL timer).
    void step(uint32_t now)
    {
        if (_phase != Phase::SETTLE) {
            return;
        }
        uint32_t t = now - _settle_start;
        if (t >= _settle_ms) {
            _edge = _settle_to;
            _phase = (_settle_to >= SHEET_H) ? Phase::OPEN : Phase::CLOSED;
            return;
        }
        float p = (float)t / (float)_settle_ms;
        float q = 1.0f - p;
        float ease = 1.0f - q * q * q;
        _edge = _settle_from + (int)std::lround((float)(_settle_to - _settle_from) * ease);
    }

    // Closes from outside. animated: it slides up (Middle); else it is gone at once (home, a rotation, the screen
    // going dark). A finger still down stays the panel's until it lifts, and does nothing more.
    void close(bool animated, uint32_t now)
    {
        _grab = Grab::NONE;
        if (_tracking) {
            _grab = Grab::SPENT;
        }
        if ((_phase == Phase::CLOSED) || (_phase == Phase::PULL)) {
            _phase = Phase::CLOSED;
            _edge = 0;
            return;
        }
        if (animated && (_edge > 0)) {
            settle(0, now);
            return;
        }
        _phase = Phase::CLOSED;
        _edge = 0;
    }

    // The sheet's rows on screen (its bottom edge), 0 to SHEET_H.
    int edge() const
    {
        return _edge;
    }

    Phase phase() const
    {
        return _phase;
    }

    // True while any of the sheet is on screen or about to be (a drag at 0 px counts): the app pauses, the keys
    // read as up, the dim shows.
    bool shown() const
    {
        return (_phase == Phase::DRAG) || (_phase == Phase::SETTLE) || (_phase == Phase::OPEN);
    }

    bool tracking() const
    {
        return _tracking;
    }

private:
    enum class Grab : uint8_t {
        NONE,
        PULL,      // the first pull from the start zone: the edge is under the finger
        SHEET,     // the sheet taken by the finger: the edge moves as far as the finger
        PENDING,   // down on the open sheet, not SLOP px away yet
        SLIDER,    // moving a slider
        BELOW,     // down below the sheet: closes it on release
        SPENT,     // closed from outside while down: nothing until the finger lifts
    };

    static int clamp_edge(int e)
    {
        return (e < 0) ? 0 : ((e > SHEET_H) ? SHEET_H : e);
    }

    // A new press. True when it is the panel's.
    bool down(int x, int y, uint32_t now)
    {
        _down_x = x;
        _down_y = y;
        _down_edge = _edge;
        _samples = 0;
        sample(y, now);
        switch (_phase) {
        case Phase::CLOSED:
            if (_blocked || (y >= START_ZONE)) {
                return false;
            }
            _phase = Phase::PULL;
            _grab = Grab::PULL;
            return true;
        case Phase::SETTLE:
            // A finger on a sliding sheet takes it where it is.
            _phase = Phase::DRAG;
            _grab = Grab::SHEET;
            return true;
        case Phase::OPEN:
            if (y < _edge) {
                _grab = Grab::PENDING;
                _slider = slider_at(x, y);
            } else {
                _grab = Grab::BELOW;
            }
            return true;
        case Phase::PULL:
        case Phase::DRAG:
            _grab = Grab::SHEET;
            return true;
        }
        return false;
    }

    void move(int x, int y, uint32_t now, TouchOut *out)
    {
        (void)now;
        int dx = x - _down_x;
        int dy = y - _down_y;
        switch (_grab) {
        case Grab::PULL:
            if (_phase == Phase::PULL) {
                if (dy < SLOP) {
                    return;
                }
                _phase = Phase::DRAG;
            }
            _edge = clamp_edge(y);
            return;
        case Grab::SHEET:
            _edge = clamp_edge(_down_edge + dy);
            return;
        case Grab::PENDING: {
            int ax = (dx < 0) ? -dx : dx;
            int ay = (dy < 0) ? -dy : dy;
            if ((ax < SLOP) && (ay < SLOP)) {
                return;
            }
            if ((_slider != Slider::NONE) && (ax >= ay)) {
                _grab = Grab::SLIDER;
                out->slider = _slider;
                out->moved = true;
                out->fraction = track_fraction(x);
                return;
            }
            _grab = Grab::SHEET;
            _phase = Phase::DRAG;
            _edge = clamp_edge(_down_edge + dy);
            return;
        }
        case Grab::SLIDER:
            out->slider = _slider;
            out->moved = true;
            out->fraction = track_fraction(x);
            return;
        case Grab::BELOW:
        case Grab::SPENT:
        case Grab::NONE:
            return;
        }
    }

    void release(int x, int y, uint32_t now, TouchOut *out)
    {
        (void)y;
        switch (_grab) {
        case Grab::PULL:
        case Grab::SHEET:
            if (_phase == Phase::PULL) {
                _phase = Phase::CLOSED;  // a tap in the start zone: nothing
                _edge = 0;
                return;
            }
            if (_phase == Phase::DRAG) {
                float v = speed(now);
                bool open = (v >= FLICK_SPEED) || ((v > -FLICK_SPEED) && (_edge * 2 >= SHEET_H));
                settle(open ? SHEET_H : 0, now);
            }
            return;
        case Grab::PENDING:
            if (_slider != Slider::NONE) {
                // A tap on a slider sets it where the finger was.
                out->slider = _slider;
                out->moved = true;
                out->released = true;
                out->fraction = track_fraction(_down_x);
            }
            return;
        case Grab::SLIDER:
            out->slider = _slider;
            out->moved = true;
            out->released = true;
            out->fraction = track_fraction(x);
            return;
        case Grab::BELOW:
            if (_phase == Phase::OPEN) {
                settle(0, now);
            }
            return;
        case Grab::SPENT:
        case Grab::NONE:
            return;
        }
    }

    void settle(int to, uint32_t now)
    {
        _settle_from = _edge;
        _settle_to = to;
        _settle_start = now;
        int way = (to > _edge) ? (to - _edge) : (_edge - to);
        uint32_t ms = (uint32_t)((uint64_t)SETTLE_MS * (uint32_t)way / SHEET_H);
        _settle_ms = (ms < SETTLE_MIN_MS) ? SETTLE_MIN_MS : ms;
        if (way == 0) {
            _phase = (to >= SHEET_H) ? Phase::OPEN : Phase::CLOSED;
            return;
        }
        _phase = Phase::SETTLE;
    }

    void sample(int y, uint32_t now)
    {
        _ring_y[_samples % RING] = y;
        _ring_t[_samples % RING] = now;
        _samples++;
    }

    // The finger's speed down the screen (px per ms, negative up) over its last FLICK_WINDOW_MS.
    float speed(uint32_t now) const
    {
        (void)now;
        if (_samples < 2) {
            return 0.0f;
        }
        int last = (int)((_samples - 1) % RING);
        int from = last;
        int n = (_samples < RING) ? _samples : RING;
        for (int k = 1; k < n; k++) {
            int i = (int)((_samples - 1 - k) % RING);
            if ((uint32_t)(_ring_t[last] - _ring_t[i]) > FLICK_WINDOW_MS) {
                break;
            }
            from = i;
        }
        uint32_t dt = _ring_t[last] - _ring_t[from];
        if ((from == last) || (dt == 0)) {
            return 0.0f;
        }
        return (float)(_ring_y[last] - _ring_y[from]) / (float)dt;
    }

    static constexpr int RING = 8;

    Phase _phase = Phase::CLOSED;
    Grab _grab = Grab::NONE;
    Slider _slider = Slider::NONE;
    bool _tracking = false;
    bool _app_touch = false;
    bool _blocked = false;
    int _edge = 0;
    int _down_x = 0;
    int _down_y = 0;
    int _down_edge = 0;
    int _settle_from = 0;
    int _settle_to = 0;
    uint32_t _settle_start = 0;
    uint32_t _settle_ms = SETTLE_MS;
    int _ring_y[RING] = {};
    uint32_t _ring_t[RING] = {};
    uint32_t _samples = 0;
};

} // namespace control_panel
