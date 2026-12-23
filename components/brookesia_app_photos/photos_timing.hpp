#pragma once

#include <cstdint>

namespace esp_brookesia::apps::photos {

// When a photo changes: on the wall clock, every 30 seconds, exactly at :00 and :30. Host tested
// (test/host/test_photos.cpp).
constexpr uint32_t HOLD_MS = 30 * 1000;           // the period, and the hold when the time is not set
constexpr uint32_t PRELOAD_LEAD_MS = 10 * 1000;   // the next photo is decoded this long before its turn
constexpr uint32_t MANUAL_SKIP_MS = 10 * 1000;    // after a manual change, a boundary closer than this is skipped
constexpr uint32_t MIN_HOLD_MS = 1000;            // an automatic change never leaves a photo shorter than this
constexpr int64_t CLOCK_SET_AFTER_MS = 1704067200000LL;  // 2024-01-01: anything earlier means SNTP has not set the time

// When the photo on screen is due to change. now_ms is lv_tick_get(); the differences are taken unsigned, so
// the 49 day wrap of the tick does not matter. wall_ms is the system time in ms since 1970 (-1 when unknown).
class SlideTimer {
public:
    // A photo started to show. With the time set the change is due at the next :00 or :30; without it,
    // HOLD_MS from now. manual: the change came from next or previous.
    void shown(uint32_t now_ms, int64_t wall_ms = -1, bool manual = false)
    {
        _shown_ms = now_ms;
        _running = true;
        uint32_t hold = HOLD_MS;
        if (wall_ms >= CLOCK_SET_AFTER_MS) {
            uint32_t to_boundary = (uint32_t)(HOLD_MS - (uint32_t)(wall_ms % HOLD_MS));
            uint32_t min_hold = manual ? MANUAL_SKIP_MS : MIN_HOLD_MS;
            hold = (to_boundary < min_hold) ? (to_boundary + HOLD_MS) : to_boundary;
        }
        _hold_ms = hold;
    }

    void stop()
    {
        _running = false;
    }

    bool running() const
    {
        return _running;
    }

    uint32_t elapsed(uint32_t now_ms) const
    {
        return _running ? (uint32_t)(now_ms - _shown_ms) : 0;
    }

    uint32_t hold_ms() const
    {
        return _hold_ms;
    }

    // Time to decode the next photo, so it is ready when its turn comes.
    bool preload_due(uint32_t now_ms) const
    {
        uint32_t at = (_hold_ms > PRELOAD_LEAD_MS) ? (_hold_ms - PRELOAD_LEAD_MS) : 0;
        return _running && (elapsed(now_ms) >= at);
    }

    // Time to switch to the next photo.
    bool advance_due(uint32_t now_ms) const
    {
        return _running && (elapsed(now_ms) >= _hold_ms);
    }

private:
    uint32_t _shown_ms = 0;
    uint32_t _hold_ms = HOLD_MS;
    bool _running = false;
};

} // namespace esp_brookesia::apps::photos
