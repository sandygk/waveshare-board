#pragma once

#include <cstdint>
#include "timer_draw.hpp"
#include "timer_logic.hpp"

// What the Timer's pictures show and which of them a change needs drawn again, apart from the app so a host
// test can check it. A plan's mask has bit i for picture i: the four ring strips, then the digits, then
// the buttons, the pin, the heart and the mode's pill. Showing or hiding the buttons, the
// pin, the heart or the pill draws nothing: their pictures always hold what they show, and only
// their visibility changes, which takes effect with the next frame.

namespace esp_brookesia::apps::timer {

constexpr unsigned PLAN_DIGITS = 1u << RING_STRIPS;
constexpr unsigned PLAN_BUTTONS = 1u << (RING_STRIPS + 1);
constexpr unsigned PLAN_PIN = 1u << (RING_STRIPS + 2);
constexpr unsigned PLAN_HEART = 1u << (RING_STRIPS + 3);
constexpr unsigned PLAN_PILL = 1u << (RING_STRIPS + 4);
constexpr unsigned PLAN_RING = (1u << RING_STRIPS) - 1;

struct Scene {
    int seconds = -1;      // the time shown
    int look = -1;         // the ring's look (the app's RingLook)
    float fraction = -1.0f;
    int buttons = -1;      // the buttons' drawn look: 1 while the middle one shows pause, else 0
    int shown = -1;        // 1 while the buttons (and the pin) show, 0 while hidden
    int pin = -1;          // the pin's drawn look: 1 filled (the video playing is the pinned one), else 0
    int heart = -1;        // the heart's drawn look: 1 filled (the video playing is a favorite), else 0
    int pill = -1;         // the pill's text (aerials::PillText), -1 before the first mode change
};

struct RedrawPlan {
    unsigned mask = 0;
    bool set_shown = false;  // show or hide the buttons' picture (wanted.shown), without drawing it
};

// The pictures to draw again to go from shown to wanted. style is the wanted look's ring style. A ring
// whose look and fraction did not change is left alone, and only the strips at the moving end are drawn
// again when it moves a little.
inline RedrawPlan plan_redraw(const Scene &shown, const Scene &wanted, bool force, const RingGeometry &g,
                              const RingStyle &style)
{
    RedrawPlan p;
    if (force) {
        p.mask = PLAN_RING | PLAN_DIGITS | PLAN_BUTTONS | PLAN_PIN | PLAN_HEART;
        if (wanted.pill >= 0) {
            p.mask |= PLAN_PILL;
        }
        p.set_shown = true;
        return p;
    }
    if (wanted.seconds != shown.seconds) {
        p.mask |= PLAN_DIGITS;
    }
    if (wanted.look != shown.look) {
        p.mask |= PLAN_RING;
    } else if (wanted.fraction != shown.fraction) {
        p.mask |= ring_strips_to_redraw(g, style, shown.fraction, wanted.fraction);
    }
    if (wanted.buttons != shown.buttons) {
        p.mask |= PLAN_BUTTONS;
    }
    if (wanted.pin != shown.pin) {
        p.mask |= PLAN_PIN;
    }
    if (wanted.heart != shown.heart) {
        p.mask |= PLAN_HEART;
    }
    if ((wanted.pill != shown.pill) && (wanted.pill >= 0)) {
        p.mask |= PLAN_PILL;
    }
    p.set_shown = (wanted.shown != shown.shown);
    return p;
}

// How many ms until the shown second (display_seconds) changes while counting down with remaining_ms
// left, or -1 at 0:00.
inline int64_t ms_to_next_second(int64_t remaining_ms)
{
    if (remaining_ms <= 0) {
        return -1;
    }
    int64_t secs = (remaining_ms + 999) / 1000;
    return remaining_ms - (secs - 1) * 1000;
}

} // namespace esp_brookesia::apps::timer
