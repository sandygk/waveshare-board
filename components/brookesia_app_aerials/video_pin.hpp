#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// The pin mode of Aerials and of the Timer, apart from the apps so a host test can check it. Each app keeps its
// own state in NVS: whether it is pinned, and the file name (no folder) of the video last shown, pinned or not.
// After a restart the app opens on that video with the same pinned state. Pinned, the video showing plays again
// when it ends instead of moving on, and previous and next still move to another video (the app stays pinned).
// Not pinned, the next video plays when one ends. NVS is written only when the flag or the video changes.

namespace esp_brookesia::apps::aerials {

// The longest file name a pin keeps, with its terminator. Longer names cannot be pinned.
constexpr size_t PIN_NAME_MAX = 128;

// How long the pin (and the Timer's other controls) stays on the screen after the last touch.
constexpr int64_t CONTROLS_SHOW_MS = 3000;

// A touch that moved at most this far in x and y is a tap, not a swipe (the Timer's TAP_SLOP).
constexpr int PIN_TAP_SLOP = 40;

inline bool is_plain_tap(int dx, int dy)
{
    return (dx <= PIN_TAP_SLOP) && (dx >= -PIN_TAP_SLOP) && (dy <= PIN_TAP_SLOP) && (dy >= -PIN_TAP_SLOP);
}

// The file name part of a path.
inline const char *pin_file_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return (slash == nullptr) ? path : slash + 1;
}

// What a tap on the pin did, so the app saves the change.
enum class PinTap {
    NONE,      // nothing (no video playing)
    PINNED,    // the app is pinned now: save the flag
    UNPINNED,  // the app is not pinned any more: save the flag
};

class VideoPin {
public:
    // The app opened with the saved flag and file name ("" for none) from NVS and `count` videos;
    // name_of(i) is video i's file name. Returns the number of the video to open on, or -1: no name saved, or
    // its file is gone (forgot() turns true; the app opens as usual with the saved pinned state).
    template <class NameOf>
    int load(bool saved_pinned, const char *saved, int count, NameOf name_of)
    {
        _pinned = saved_pinned;
        _index = -1;
        _name[0] = '\0';
        _forgot = false;
        if ((saved == nullptr) || (saved[0] == '\0')) {
            return -1;
        }
        for (int i = 0; i < count; i++) {
            if (strcmp(name_of(i), saved) == 0) {
                _index = i;
                copy_name(saved);
                return i;
            }
        }
        _forgot = true;
        return -1;
    }

    // True when the last load() found a saved name whose file is not on the card.
    bool forgot() const
    {
        return _forgot;
    }

    // The app is pinned: the icon shows filled, whatever video plays.
    bool pinned() const
    {
        return _pinned;
    }

    // The video number the pin last saw (load or shown), or -1.
    int index() const
    {
        return _index;
    }

    // The file name of the video last shown (or saved), "" when there is none.
    const char *name() const
    {
        return _name;
    }

    // A tap on the pin while a video plays (current >= 0): toggles the mode. Only the flag changes; the video
    // is saved by shown().
    PinTap tap(int current)
    {
        if (current < 0) {
            return PinTap::NONE;
        }
        _pinned = !_pinned;
        return _pinned ? PinTap::PINNED : PinTap::UNPINNED;
    }

    // Video `current` (file name `name`) started playing, pinned or not. Returns true when the saved name has
    // to change, so the app writes it; the same video again returns false.
    bool shown(int current, const char *name)
    {
        if ((name == nullptr) || (strlen(name) >= PIN_NAME_MAX)) {
            return false;
        }
        _index = current;
        if (strcmp(_name, name) == 0) {
            return false;
        }
        copy_name(name);
        return true;
    }

private:
    void copy_name(const char *name)
    {
        size_t n = strlen(name);
        if (n >= PIN_NAME_MAX) {
            n = PIN_NAME_MAX - 1;
        }
        memcpy(_name, name, n);
        _name[n] = '\0';
    }

    bool _pinned = false;
    int _index = -1;
    char _name[PIN_NAME_MAX] = "";
    bool _forgot = false;
};

// The video to play when video `current` ended. Pinned, the same one plays again (nothing moves on by
// itself), unless it could not be opened; else next() gives the order's next video, as before.
template <class Next>
int video_after_end(const VideoPin &pin, int current, bool open_failed, Next next)
{
    if (pin.pinned() && (current >= 0) && !open_failed) {
        return current;
    }
    return next();
}

// Aerials has no other controls on the screen: a plain tap (not a swipe) shows the pin for CONTROLS_SHOW_MS,
// the Timer's delay, and it hides by itself. A tap on the pin acts only if the pin was showing when the
// finger went down, so a tap on the hidden pin only shows it. The keys never show it.
class PinReveal {
public:
    // A finger went down.
    void press(int64_t now_ms)
    {
        _down_acts = shown(now_ms);
    }

    // A plain tap came up; on_pin: it went down on the pin's target. Shows the pin (or keeps it showing) and
    // returns true when the tap should pin or unpin.
    bool tap(bool on_pin, int64_t now_ms)
    {
        bool acts = _down_acts && on_pin;
        _down_acts = false;
        _ever = true;
        _last_ms = now_ms;
        return acts;
    }

    // The touch was a swipe: it neither shows the pin nor acts on it.
    void swipe()
    {
        _down_acts = false;
    }

    bool shown(int64_t now_ms) const
    {
        return _ever && ((now_ms - _last_ms) < CONTROLS_SHOW_MS);
    }

    void hide()
    {
        _ever = false;
        _down_acts = false;
    }

private:
    int64_t _last_ms = 0;
    bool _ever = false;
    bool _down_acts = false;
};

} // namespace esp_brookesia::apps::aerials
