#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

// When the screen turns off on its own, and how it comes back. Host tested (test/host/test_screen_idle.cpp).
//
// The idle time counts only on the quiet screens: the launcher, Settings, Poker, Orbit Duet (its menu and a game
// alike: only a touch or key counts there, so a game left alone idles out), 4 in a Row, and the Timer while it is
// set or paused. Never while a video plays (Aerials, Video) and never while the Timer counts down or rings; moving to
// one of those turns the screen on at once. What idle does depends on the power (Power, from the AXP2101's VBUS good
// bit, so any charger counts, not only a data link to the Mac):
// - On battery the screen turns off after IDLE_MS and, with a sleep callback (screen_idle.hpp), the board powers off.
// - On external power (USB) the screen turns off after USB_SCREEN_OFF_MS with audio muted, and the board keeps running
//   (Wi-Fi and USB stay up); after USB_HIBERNATE_MS idle it hibernates (a hibernate callback).
// A change of power while idle switches rules at once, on the time already spent idle: unplugged with the screen
// off on USB, it powers off at once. The first touch or key after the screen went off only turns it on: the app
// never sees it. A short press of Middle in Settings (SleepKey) powers the board off on battery and turns the screen
// off on USB; after a power on the key that did it is swallowed the same way.
namespace screen_idle {

constexpr uint32_t IDLE_MS = 5 * 60 * 1000;
constexpr uint32_t USB_SCREEN_OFF_MS = 10 * 60 * 1000;
constexpr uint32_t USB_HIBERNATE_MS = 24u * 60 * 60 * 1000;

// Where the board's power comes from: BATTERY also while the AXP2101 has not been read yet.
enum class Power : uint8_t {
    BATTERY,
    USB,  // VBUS good: a charger or a computer, with or without a data link
};

// The idle times of each rule.
struct IdleTimes {
    uint32_t battery_off_ms = IDLE_MS;
    uint32_t usb_off_ms = USB_SCREEN_OFF_MS;
    uint32_t usb_hibernate_ms = USB_HIBERNATE_MS;
};

// "20 s", "5 min", "10 min", "1 day", "2 h": for the log.
inline void duration_text(uint32_t ms, char *buf, size_t n)
{
    uint32_t s = ms / 1000;
    if ((s >= 86400) && (s % 86400 == 0)) {
        snprintf(buf, n, "%u day%s", (unsigned)(s / 86400), (s == 86400) ? "" : "s");
    } else if ((s >= 3600) && (s % 3600 == 0)) {
        snprintf(buf, n, "%u h", (unsigned)(s / 3600));
    } else if ((s >= 60) && (s % 60 == 0)) {
        snprintf(buf, n, "%u min", (unsigned)(s / 60));
    } else {
        snprintf(buf, n, "%u s", (unsigned)s);
    }
}

constexpr int KEY_COUNT = 3;

enum class Screen {
    LAUNCHER,       // no app on screen
    SETTINGS,
    TIMER_STOPPED,  // the Timer, set or paused
    TIMER_BUSY,     // the Timer, counting down or ringing
    POKER,          // Poker: idles like Settings, but reads its own keys (Middle checks, calls and deals)
    ORBIT,          // Orbit Duet, in the menu or in a game: idles like Poker (its own keys and touches count as input)
    DROP_FOUR,      // 4 in a Row, in the menu or in a game: idles like Poker (it reads its own keys)
    OTHER,          // any other app (Aerials, Video, ...)
};

inline bool may_turn_off(Screen screen)
{
    return (screen == Screen::LAUNCHER) || (screen == Screen::SETTINGS) || (screen == Screen::TIMER_STOPPED) ||
           (screen == Screen::POKER) || (screen == Screen::ORBIT) || (screen == Screen::DROP_FOUR);
}

// What is on screen, from Brookesia's active app (nullptr: none, the launcher shows) and, for the Timer,
// whether it is set or paused.
inline Screen classify(const char *active_app, bool timer_stopped)
{
    if (active_app == nullptr) {
        return Screen::LAUNCHER;
    }
    if (strcmp(active_app, "Settings") == 0) {
        return Screen::SETTINGS;
    }
    if (strcmp(active_app, "Aerials Timer") == 0) {
        return timer_stopped ? Screen::TIMER_STOPPED : Screen::TIMER_BUSY;
    }
    if (strcmp(active_app, "Poker") == 0) {
        return Screen::POKER;
    }
    if (strcmp(active_app, "Orbit Duet") == 0) {
        return Screen::ORBIT;
    }
    if (strcmp(active_app, "4 in a Row") == 0) {
        return Screen::DROP_FOUR;
    }
    return Screen::OTHER;
}

// The screen's name for the log.
inline const char *screen_name(Screen screen)
{
    switch (screen) {
    case Screen::LAUNCHER:
        return "the launcher";
    case Screen::SETTINGS:
        return "Settings";
    case Screen::TIMER_STOPPED:
        return "the stopped Timer";
    case Screen::TIMER_BUSY:
        return "the running Timer";
    case Screen::POKER:
        return "Poker";
    case Screen::ORBIT:
        return "Orbit Duet";
    case Screen::DROP_FOUR:
        return "4 in a Row";
    case Screen::OTHER:
        break;
    }
    return "an app";
}

// Every screen where may_turn_off holds, as one list for the boot log ("the launcher, Settings, ... and 4 in a
// Row"), so the log can never fall behind may_turn_off.
inline void quiet_screens_text(char *buf, size_t n)
{
    constexpr Screen ALL[] = {Screen::LAUNCHER, Screen::SETTINGS, Screen::TIMER_STOPPED, Screen::TIMER_BUSY,
                              Screen::POKER,    Screen::ORBIT,    Screen::DROP_FOUR,     Screen::OTHER};
    int total = 0;
    for (Screen s : ALL) {
        total += may_turn_off(s) ? 1 : 0;
    }
    size_t at = 0;
    if (n > 0) {
        buf[0] = '\0';
    }
    int done = 0;
    for (Screen s : ALL) {
        if (!may_turn_off(s)) {
            continue;
        }
        const char *sep = (done == 0) ? "" : ((done == total - 1) ? " and " : ", ");
        int w = snprintf(buf + at, (at < n) ? n - at : 0, "%s%s", sep, screen_name(s));
        if (w > 0) {
            at += (size_t)w;
        }
        done++;
    }
}

// The screens with no app reading the keys, where this component reads them itself: Settings, and the
// launcher, whose folders and highlight get the levels from here (ScreenIdleConfig::launcher_keys). In the
// Timer the app reads them and passes each level through key().
inline bool reads_keys_itself(Screen screen)
{
    return (screen == Screen::LAUNCHER) || (screen == Screen::SETTINGS);
}

// Where a short press of Middle puts the board to sleep at once: Settings, where Middle does nothing else.
// On the launcher Middle opens the highlighted folder or app (main/launcher_nav.hpp, since 2026-12-06), the
// Timer uses it to start and pause, Aerials for its display mode.
inline bool middle_sleeps(Screen screen)
{
    return screen == Screen::SETTINGS;
}

// One polled key on the screens where this component reads the keys. The level when polling starts
// counts as released (the power key's resting level on GPIO16 depends on the board), and a change counts
// once it holds for STABLE_SAMPLES polls in a row, as the apps' own key reading does.
class KeyLevel {
public:
    static constexpr int STABLE_SAMPLES = 2;

    void start(int resting_level)
    {
        _resting = resting_level;
        _down = false;
        _count = 0;
    }

    // Starts with the resting level known (saved at a power off), so a key still held from the power on reads
    // as held at once instead of being taken for the rest.
    void start_known(int resting_level, int level)
    {
        _resting = resting_level;
        _down = (level != resting_level);
        _count = 0;
    }

    // Feeds one sample; returns true while the key is held.
    bool update(int level)
    {
        bool down = (level != _resting);
        if (down == _down) {
            _count = 0;
        } else if (++_count >= STABLE_SAMPLES) {
            _count = 0;
            _down = down;
        }
        return _down;
    }

private:
    int _resting = 1;
    bool _down = false;
    int _count = 0;
};

// Middle's "sleep now": a short press in Settings. It acts on the release only, and only
// when the press was shorter than LONG_MS (the Timer's rule): holding the power key powers the board off
// through the AXP2101, so a long press must never do anything here. The press must start and end on a
// screen where Middle sleeps.
class SleepKey {
public:
    static constexpr uint32_t LONG_MS = 700;

    // down: Middle as the screen sees it (after the wake filter; false where this component does not read
    // the keys). Returns true on the release that puts the board to sleep.
    bool update(bool down, Screen screen, uint32_t now)
    {
        bool here = middle_sleeps(screen);
        if (down && !_down) {
            _down = true;
            _since = now;
            _counts = here;
            return false;
        }
        if (!down && _down) {
            _down = false;
            bool sleep = _counts && here && ((uint32_t)(now - _since) < LONG_MS);
            _counts = false;
            return sleep;
        }
        if (!here) {
            _counts = false;
        }
        return false;
    }

private:
    bool _down = false;
    bool _counts = false;
    uint32_t _since = 0;
};

// Times are milliseconds from any clock that wraps at 2^32 (lv_tick_get).
class IdleScreen {
public:
    // idle_ms: the battery rule's time (the USB rule keeps its defaults).
    explicit IdleScreen(uint32_t idle_ms = IDLE_MS)
    {
        _times.battery_off_ms = idle_ms;
    }
    explicit IdleScreen(const IdleTimes &times) : _times(times) {}

    // Boot: the screen is on and the idle time starts now.
    void start(Screen screen, uint32_t now)
    {
        _screen = screen;
        note_input(now);
        _off = false;
    }

    // The power now (the AXP2101's VBUS good bit). The rule switches at once; the time spent idle so far
    // counts for the new rule at the next update.
    void set_power(Power power)
    {
        _power = power;
    }

    Power power() const
    {
        return _power;
    }

    // The idle time after which the screen turns off under the rule in force.
    uint32_t off_ms() const
    {
        return (_power == Power::USB) ? _times.usb_off_ms : _times.battery_off_ms;
    }

    const IdleTimes &times() const
    {
        return _times;
    }

    // What is on screen now; call it often (every LVGL timer tick). Turns the screen off once the quiet
    // screen has had no input for the idle time, and on at once when a busy screen takes over. Coming
    // to a quiet screen from a busy one starts the idle time again, so the idle time is spent there.
    void update(Screen screen, uint32_t now)
    {
        if (may_turn_off(screen) && !may_turn_off(_screen)) {
            note_input(now);
        }
        _screen = screen;
        _now = now;
        if (!may_turn_off(screen)) {
            _off = false;
            return;
        }
        if (!_off && (idle_for() >= off_ms())) {
            _off = true;
            _off_count++;
        }
    }

    // How long the quiet screen has had no input, at the last update.
    uint32_t idle_for() const
    {
        return (uint32_t)(_now - _last_input);
    }

    // Turns the screen off now, whatever the idle time (Middle in Settings on USB). The first touch or key turns
    // it on again as after idle.
    void turn_off_now()
    {
        if (!_off) {
            _off = true;
            _off_count++;
        }
    }

    // On battery with the screen off: the board should power off now (with a sleep callback).
    bool power_off_due() const
    {
        return _off && (_power == Power::BATTERY);
    }

    // On USB with the screen off and no input for the hibernate time: the board should hibernate now.
    bool hibernate_due() const
    {
        return _off && (_power == Power::USB) && may_turn_off(_screen) && (idle_for() >= _times.usb_hibernate_ms);
    }

    // Something outside the screen is in use (an SD card upload over USB): counts as input.
    void activity(uint32_t now)
    {
        note_input(now);
    }

    // After a power on by key index: the key reads as up until it is released, so the press that turned
    // the board on does nothing else. Harmless when the key is already up: it ends at the first up reading.
    void swallow_wake_key(int index)
    {
        if ((index >= 0) && (index < KEY_COUNT)) {
            _swallow_key[index] = true;
        }
    }

    // True while a key that woke the screen or the board is still held.
    bool key_swallowed() const
    {
        for (bool held : _swallow_key) {
            if (held) {
                return true;
            }
        }
        return false;
    }

    // One touch reading. Returns true when LVGL must see it as released: the touch that turned the
    // screen on, from the press until the finger lifts, so it never taps, swipes or goes home.
    bool touch(bool pressed, uint32_t now)
    {
        if (pressed) {
            note_input(now);
            if (_off) {
                _off = false;
                _swallow_touch = true;
            }
        }
        if (!pressed) {
            _swallow_touch = false;
            return false;
        }
        return _swallow_touch;
    }

    // The control panel (components/control_panel) on screen or not. While it is, and for PANEL_KEY_GRACE_MS after
    // it went away, a key that goes down reads as up to the app until it is released: Middle closes the panel
    // (PanelMiddle) and must do nothing else, and First and Last do nothing while it is open.
    static constexpr uint32_t PANEL_KEY_GRACE_MS = 150;
    void set_panel(bool shown, uint32_t now)
    {
        if (_panel && !shown) {
            _panel_closed_at = now;
            _panel_was_open = true;
        }
        _panel = shown;
    }

    bool panel_takes_keys(uint32_t now) const
    {
        return _panel || (_panel_was_open && ((uint32_t)(now - _panel_closed_at) < PANEL_KEY_GRACE_MS));
    }

    // One key level (debounced, true while held). Returns the level the app must see: up for the key that
    // turned the screen on, until it is released, so neither its press nor its release acts; up as well for a
    // key pressed while the control panel is open.
    bool key(int index, bool down, uint32_t now)
    {
        if ((index < 0) || (index >= KEY_COUNT)) {
            return down;
        }
        if (down) {
            note_input(now);
            if (_off) {
                _off = false;
                _swallow_key[index] = true;
            } else if (panel_takes_keys(now)) {
                _swallow_key[index] = true;
            }
        } else {
            _swallow_key[index] = false;
        }
        return down && !_swallow_key[index];
    }

    bool off() const
    {
        return _off;
    }

    // How many times the screen has turned off, for the log.
    int off_count() const
    {
        return _off_count;
    }

    Screen screen() const
    {
        return _screen;
    }

private:
    // Input (or a fresh idle time) at now: idle_for counts from here.
    void note_input(uint32_t now)
    {
        _last_input = now;
        _now = now;
    }

    IdleTimes _times;
    Power _power = Power::BATTERY;
    Screen _screen = Screen::LAUNCHER;
    uint32_t _last_input = 0;
    uint32_t _now = 0;
    bool _off = false;
    bool _swallow_touch = false;
    bool _swallow_key[KEY_COUNT] = {};
    int _off_count = 0;
    bool _panel = false;
    bool _panel_was_open = false;
    uint32_t _panel_closed_at = 0;
};

// Middle closes the control panel: on the release of a press that began while the panel was on screen, on every
// screen (the keys as this component polls them, whoever else reads them). The release, as for SleepKey, so the
// press is over before anything happens.
class PanelMiddle {
public:
    bool update(bool down, bool panel_shown)
    {
        bool close = false;
        if (down && !_down) {
            _armed = panel_shown;
        } else if (!down && _down) {
            close = _armed;
            _armed = false;
        }
        _down = down;
        return close;
    }

private:
    bool _down = false;
    bool _armed = false;
};

} // namespace screen_idle
