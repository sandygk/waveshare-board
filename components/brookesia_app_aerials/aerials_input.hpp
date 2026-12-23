#pragma once

#include <cstdint>

namespace esp_brookesia::apps::aerials {

// Turns the press and release events of the full screen input object into touches. A press that starts
// within BOUNCE_MS of the last release is the same finger: the touch controller reported a release in the
// middle of one touch (a lost frame or a controller reset), so it does not start a new tap or swipe.
class TapFilter {
public:
    static constexpr uint32_t BOUNCE_MS = 200;

    // Returns false when the press is a bounce of the last touch.
    bool press(uint32_t now_ms)
    {
        _counts = !_released_once || ((uint32_t)(now_ms - _last_release_ms) >= BOUNCE_MS);
        _down = true;
        return _counts;
    }

    // Returns true when the release ends a press that counted.
    bool release(uint32_t now_ms)
    {
        bool counts = _down && _counts;
        _down = false;
        _released_once = true;
        _last_release_ms = now_ms;
        return counts;
    }

private:
    bool _down = false;
    bool _counts = false;
    bool _released_once = false;
    uint32_t _last_release_ms = 0;
};

// Next and previous wait until the video asked for by the last skip has shown a frame, so everything one
// tap produces moves the playlist by one video. A switch that shows nothing (a file that does not decode)
// stops blocking after MAX_WAIT_MS.
class SkipGate {
public:
    static constexpr uint32_t MAX_WAIT_MS = 1500;

    // switch_pending: the player has not shown a frame of the last file it was switched to.
    bool try_skip(bool switch_pending, uint32_t now_ms)
    {
        if (switch_pending && _skipped_once && ((uint32_t)(now_ms - _last_skip_ms) < MAX_WAIT_MS)) {
            _dropped++;
            return false;
        }
        _skipped_once = true;
        _last_skip_ms = now_ms;
        return true;
    }

    uint32_t dropped() const
    {
        return _dropped;
    }

private:
    bool _skipped_once = false;
    uint32_t _last_skip_ms = 0;
    uint32_t _dropped = 0;
};

} // namespace esp_brookesia::apps::aerials
