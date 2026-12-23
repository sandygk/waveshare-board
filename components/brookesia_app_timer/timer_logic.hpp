#pragma once

#include <cstdint>
#include <cstdio>

// The Timer app's rules, kept free of LVGL and ESP-IDF so the host tests can run them: the state machine
// (set, running, paused, ringing), what each key does in each state, the 1:00 to 99:00 limits, the full
// time and the ring's scale, holds that repeat, and which half of the screen a tap lands on.

namespace esp_brookesia::apps::timer {

enum class TimerState {
    SET,      // shows the full time; also the screen after it rang
    RUNNING,
    PAUSED,
    RINGING,  // reached 0:00: the ring pulses and the chime plays until a key
};

enum class Key {
    FIRST,   // GPIO0
    MIDDLE,  // GPIO16, the power key
    LAST,    // GPIO18
};
constexpr int KEY_COUNT = 3;

enum class KeyEvent {
    PRESS,   // a press (Middle: a short press, on release)
    REPEAT,  // one more step of a hold (First and Last only)
};

constexpr int64_t MINUTE_MS = 60 * 1000;
constexpr int MIN_MINUTES = 1;
constexpr int MAX_MINUTES = 99;
constexpr int64_t MIN_MS = MIN_MINUTES * MINUTE_MS;
constexpr int64_t MAX_MS = MAX_MINUTES * MINUTE_MS;
constexpr int PRESS_STEP_MINUTES = 1;
constexpr int HOLD_STEP_MINUTES = 5;
constexpr int DEFAULT_MINUTES = 10;

inline int clamp_minutes(int minutes)
{
    return (minutes < MIN_MINUTES) ? MIN_MINUTES : ((minutes > MAX_MINUTES) ? MAX_MINUTES : minutes);
}

// One step down: never below 1:00, and a time already under 1:00 stays as it is (a step never adds time).
inline int64_t step_down(int64_t ms, int64_t step)
{
    int64_t floor = (ms < MIN_MS) ? ms : MIN_MS;
    int64_t v = ms - step;
    return (v < floor) ? floor : v;
}

// One step up: never above 99:00, and a step never takes time away.
inline int64_t step_up(int64_t ms, int64_t step)
{
    int64_t ceiling = (ms > MAX_MS) ? ms : MAX_MS;
    int64_t v = ms + step;
    return (v > ceiling) ? ceiling : v;
}

// A hold step up: the next multiple of step above ms (7:23 goes to 10:00, 10:00 to 15:00), never above 99:00.
inline int64_t snap_up(int64_t ms, int64_t step)
{
    int64_t ceiling = (ms > MAX_MS) ? ms : MAX_MS;
    int64_t v = (ms / step + 1) * step;
    return (v > ceiling) ? ceiling : v;
}

// A hold step down: the next multiple of step below ms (17:00 goes to 15:00, 7:23 to 5:00), never below 1:00.
inline int64_t snap_down(int64_t ms, int64_t step)
{
    int64_t floor = (ms < MIN_MS) ? ms : MIN_MS;
    int64_t v = (ms > 0) ? ((ms - 1) / step) * step : 0;
    return (v < floor) ? floor : v;
}

// Whole seconds to show: rounded up, so a 10:00 run shows 10:00 until a full second has passed and
// reaches 0:00 exactly when it ends.
inline int display_seconds(int64_t remaining_ms)
{
    if (remaining_ms <= 0) {
        return 0;
    }
    return (int)((remaining_ms + 999) / 1000);
}

// "M:SS" under ten minutes, "MM:SS" from ten, at most "99:59". out needs 6 bytes.
inline void format_time(int seconds, char *out, size_t len)
{
    if (seconds < 0) {
        seconds = 0;
    }
    if (seconds > MAX_MINUTES * 60 + 59) {
        seconds = MAX_MINUTES * 60 + 59;
    }
    unsigned m = (unsigned)seconds / 60 % 100;
    unsigned s = (unsigned)seconds % 60;
    snprintf(out, len, "%u:%02u", m, s);
}

class TimerModel {
public:
    explicit TimerModel(int full_minutes = DEFAULT_MINUTES)
    {
        _full_ms = clamp_minutes(full_minutes) * MINUTE_MS;
        _remaining_ms = _full_ms;
        _ring_total_ms = _full_ms;
    }

    // Before the board sleeps: what to keep. Only a set or paused Timer is saved (the board never sleeps while
    // it counts down or rings); set saves its full time as the time left.
    bool sleep_save(int64_t now_ms, bool *paused, int *full_minutes, int64_t *remaining) const
    {
        if ((_state != TimerState::SET) && (_state != TimerState::PAUSED)) {
            return false;
        }
        *paused = (_state == TimerState::PAUSED);
        *full_minutes = this->full_minutes();
        *remaining = remaining_ms(now_ms);
        return true;
    }

    // After a power on: the Timer as it was saved. Set shows its full time; paused keeps the time left
    // (never more than the full time; nothing left opens set) and the ring at the same place, since the
    // ring's scale is always the full time while set or paused.
    void restore(int full_minutes, int64_t remaining_ms, bool paused)
    {
        *this = TimerModel(full_minutes);
        if (!paused || (remaining_ms <= 0)) {
            return;
        }
        _remaining_ms = (remaining_ms < _full_ms) ? remaining_ms : _full_ms;
        _state = TimerState::PAUSED;
    }

    TimerState state() const
    {
        return _state;
    }

    // The time set before starting, in whole minutes. First and Last change it from the full time, never from
    // the time left.
    int full_minutes() const
    {
        return (int)(_full_ms / MINUTE_MS);
    }

    int64_t remaining_ms(int64_t now_ms) const
    {
        if (_state == TimerState::RUNNING) {
            int64_t left = _deadline_ms - now_ms;
            return (left > 0) ? left : 0;
        }
        if (_state == TimerState::RINGING) {
            return 0;
        }
        return _remaining_ms;
    }

    // What the ring shows, 0..1: the time gone over the ring's scale, so the ring fills clockwise from empty at
    // the start to full at 0:00. The scale is the full time. Ringing is a full ring; setting is an empty one.
    float ring_fraction(int64_t now_ms) const
    {
        if (_state == TimerState::RINGING) {
            return 1.0f;
        }
        if ((_state == TimerState::SET) || (_ring_total_ms <= 0)) {
            return 0.0f;
        }
        float f = 1.0f - (float)remaining_ms(now_ms) / (float)_ring_total_ms;
        return (f < 0.0f) ? 0.0f : ((f > 1.0f) ? 1.0f : f);
    }

    // Running reaches 0:00: ringing. Returns true when it just started ringing.
    bool tick(int64_t now_ms)
    {
        if ((_state == TimerState::RUNNING) && (now_ms >= _deadline_ms)) {
            _state = TimerState::RINGING;
            _remaining_ms = 0;
            return true;
        }
        return false;
    }

    void on_key(Key key, KeyEvent event, int64_t now_ms)
    {
        tick(now_ms);
        int k = (int)key;
        if (_state == TimerState::RINGING) {
            if (event == KeyEvent::PRESS) {
                // Any key only stops the chime; the hold that may follow does nothing.
                stop_ringing();
                _repeat_ok[k] = false;
            }
            return;
        }
        if (event == KeyEvent::REPEAT) {
            if (!_repeat_ok[k] || (key == Key::MIDDLE)) {
                return;
            }
            reset_if_moved();
            adjust(key == Key::LAST, HOLD_STEP_MINUTES * MINUTE_MS, true);
            return;
        }
        _repeat_ok[k] = (key != Key::MIDDLE);
        switch (key) {
        case Key::MIDDLE:
            toggle(now_ms);
            break;
        case Key::FIRST:
            if (moved()) {
                reset_if_moved();
            } else {
                adjust(false, PRESS_STEP_MINUTES * MINUTE_MS, true);
            }
            break;
        case Key::LAST:
            reset_if_moved();
            adjust(true, PRESS_STEP_MINUTES * MINUTE_MS, true);
            break;
        }
    }

private:
    // Moved: the time left differs from the full time (running, or paused part way). First and Last then
    // ignore the time left and work from the full time.
    bool moved() const
    {
        if (_state == TimerState::RUNNING) {
            return true;
        }
        return (_state == TimerState::PAUSED) && (_remaining_ms != _full_ms);
    }

    // First or Last (a press or a hold) on a moved timer pauses it and goes back to the full time with the
    // ring reset. Not moved: nothing changes.
    void reset_if_moved()
    {
        if (!moved()) {
            return;
        }
        _remaining_ms = _full_ms;
        _ring_total_ms = _full_ms;
        _state = TimerState::PAUSED;
    }

    void stop_ringing()
    {
        _state = TimerState::SET;
        _remaining_ms = _full_ms;
        _ring_total_ms = _full_ms;
    }

    void toggle(int64_t now_ms)
    {
        switch (_state) {
        case TimerState::SET:
            _remaining_ms = _full_ms;
            _ring_total_ms = _full_ms;
            start(now_ms);
            break;
        case TimerState::PAUSED:
            start(now_ms);
            break;
        case TimerState::RUNNING:
            _remaining_ms = remaining_ms(now_ms);
            _state = TimerState::PAUSED;
            break;
        case TimerState::RINGING:
            break;
        }
    }

    void start(int64_t now_ms)
    {
        if (_remaining_ms <= 0) {
            _remaining_ms = _full_ms;
            _ring_total_ms = _full_ms;
        }
        _deadline_ms = now_ms + _remaining_ms;
        _state = TimerState::RUNNING;
    }

    int64_t stepped(bool up, int64_t ms, int64_t step, bool snap) const
    {
        if (snap) {
            return up ? snap_up(ms, step) : snap_down(ms, step);
        }
        return up ? step_up(ms, step) : step_down(ms, step);
    }

    // snap: a press or a hold step, which goes to the next multiple of step (a full minute for a press, a multiple
    // of 5 for a hold) instead of adding step. Only Set and paused at the full time get here (a moved timer is
    // reset first), so the full time follows.
    void adjust(bool up, int64_t step, bool snap = false)
    {
        if ((_state != TimerState::SET) && (_state != TimerState::PAUSED)) {
            return;
        }
        int minutes = clamp_minutes((int)(stepped(up, _full_ms, step, snap) / MINUTE_MS));
        _full_ms = minutes * MINUTE_MS;
        _remaining_ms = _full_ms;
        _ring_total_ms = _full_ms;
    }

    TimerState _state = TimerState::SET;
    int64_t _full_ms = 0;
    int64_t _remaining_ms = 0;   // SET and PAUSED
    int64_t _deadline_ms = 0;    // RUNNING
    int64_t _ring_total_ms = 0;
    bool _repeat_ok[KEY_COUNT] = {};
};

// Turns one key's debounced level into PRESS and REPEAT events.
//  - First and Last: PRESS when the key goes down, then a REPEAT after HOLD_MS and every REPEAT_MS while
//    it stays down.
//  - Middle (on_release): PRESS when it comes up after less than LONG_MS. A longer press does nothing,
//    since holding the power key powers the board off.
class KeyHold {
public:
    static constexpr uint32_t HOLD_MS = 600;
    static constexpr uint32_t REPEAT_MS = 350;
    static constexpr uint32_t LONG_MS = 700;

    explicit KeyHold(bool on_release = false) : _on_release(on_release) {}

    // Feeds the level now; returns true and sets *event when something happened.
    bool update(bool down, uint32_t now_ms, KeyEvent *event)
    {
        if (down && !_down) {
            _down = true;
            _since = now_ms;
            _next_repeat = now_ms + HOLD_MS;
            if (!_on_release) {
                *event = KeyEvent::PRESS;
                return true;
            }
            return false;
        }
        if (!down && _down) {
            _down = false;
            if (_on_release && ((uint32_t)(now_ms - _since) < LONG_MS)) {
                *event = KeyEvent::PRESS;
                return true;
            }
            return false;
        }
        if (down && !_on_release && ((int32_t)(now_ms - _next_repeat) >= 0)) {
            _next_repeat += REPEAT_MS;
            *event = KeyEvent::REPEAT;
            return true;
        }
        return false;
    }

private:
    bool _on_release;
    bool _down = false;
    uint32_t _since = 0;
    uint32_t _next_repeat = 0;
};

// The five controls under the digits, left to right. A touch that moved more than TAP_SLOP (a swipe,
// Brookesia's home gesture) is not a tap.
enum class Button {
    NONE,
    PREV,    // the previous video
    MINUS,   // what a First key press does
    PLAY,    // start, pause, resume; while ringing it stops the chime
    PLUS,    // what a Last key press does
    NEXT,    // the next video
    PIN,     // the pin in the top left corner: pins or unpins the video playing
    HEART,   // the heart in the bottom right corner: marks or unmarks the video playing as a favorite
};
constexpr int TAP_SLOP = 40;

// True when a touch that went down at (press) and up at (release) is a tap, not a swipe.
inline bool is_tap(int press_x, int press_y, int release_x, int release_y)
{
    int dx = release_x - press_x;
    int dy = release_y - press_y;
    return (dx <= TAP_SLOP) && (dx >= -TAP_SLOP) && (dy <= TAP_SLOP) && (dy >= -TAP_SLOP);
}

// The buttons (previous, −, play or pause, +, next) show only after a touch: for ICONS_SHOW_MS after the last touch,
// or ICONS_SHOW_AFTER_START_MS once a tap starts the timer; then all five hide together, in every state. The
// keys never show, hide or extend them. A touch shows them as soon as it goes down; the tap (on release) acts
// only when they were already showing at that moment, so a tap on hidden buttons only brings them back.
constexpr int64_t ICONS_SHOW_MS = 3000;
constexpr int64_t ICONS_SHOW_AFTER_START_MS = 1000;

class ButtonPanel {
public:
    // The app opened: show them.
    void show(int64_t now_ms)
    {
        _last_ms = now_ms;
        _show_ms = ICONS_SHOW_MS;
    }

    // A tap just started the timer: the buttons hide after 1 s instead of 3 s.
    void started(int64_t now_ms)
    {
        _last_ms = now_ms;
        _show_ms = ICONS_SHOW_AFTER_START_MS;
    }

    bool shown(int64_t now_ms) const
    {
        return (now_ms - _last_ms) < _show_ms;
    }

    // A finger went down on the screen: show them now. The tap that may follow acts only if they were showing.
    void touch_down(int64_t now_ms)
    {
        _down_acts = shown(now_ms);
        show(now_ms);
    }

    // The finger came up on button `hit` (NONE: elsewhere, or a swipe). Returns the button to act on: NONE
    // when the tap only brought the buttons back (they were hidden when it went down, or it hit nothing).
    Button tap(Button hit, int64_t now_ms)
    {
        bool acts = _down_acts && (hit != Button::NONE);
        _down_acts = false;
        show(now_ms);
        return acts ? hit : Button::NONE;
    }

private:
    int64_t _last_ms = -ICONS_SHOW_MS;
    int64_t _show_ms = ICONS_SHOW_MS;
    bool _down_acts = false;
};

// A key press or hold step: only the timer changes. The buttons on the screen stay as they are (shown or
// hidden, with the time they have left), since only a touch shows them.
inline void key_input(TimerModel &model, ButtonPanel &panel, Key key, KeyEvent event, int64_t now_ms)
{
    (void)panel;
    model.on_key(key, event, now_ms);
}

// A tap came up on button `hit`. Play starts, pauses or resumes the timer (while ringing it stops the chime)
// and a start shortens the buttons' time to 1 s. − and + do exactly what a First or Last key press does (a
// tap is one press: it never repeats like a held key). Returns the button that acted, so the caller plays the
// previous or next video; NONE when the tap only showed the buttons.
inline Button tap_input(TimerModel &model, ButtonPanel &panel, Button hit, int64_t now_ms)
{
    Button b = panel.tap(hit, now_ms);
    if (b == Button::MINUS) {
        model.on_key(Key::FIRST, KeyEvent::PRESS, now_ms);
    } else if (b == Button::PLUS) {
        model.on_key(Key::LAST, KeyEvent::PRESS, now_ms);
    } else if (b == Button::PLAY) {
        model.on_key(Key::MIDDLE, KeyEvent::PRESS, now_ms);
        if (model.state() == TimerState::RUNNING) {
            panel.started(now_ms);
        }
    }
    return b;
}

} // namespace esp_brookesia::apps::timer
