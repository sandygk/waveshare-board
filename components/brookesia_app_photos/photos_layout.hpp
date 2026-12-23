#pragma once

#include <cstdint>

namespace esp_brookesia::apps::photos {

// The clock and the date title over a photo are Aerials Clock's: fonts, opacities, shadow and places all
// come from aerials_text.hpp, which both apps read.
constexpr int SCREEN = 480;

// What shows for the middle key's settings, Show clock and Show title and the analog step (the Aerials
// modes): both, the clock in the corner and the date title; clock only, the center clock; the analog clock
// alone; title only; nothing. The clock shows only once SNTP set the time, and the title only for a photo
// whose name has a date.
struct Visible {
    bool corner_clock;
    bool center_clock;
    bool title;
    bool analog_clock = false;
};

inline Visible visible_for(bool show_clock, bool show_title, bool clock_valid, bool has_date, bool analog = false)
{
    Visible v = {};
    bool clock = show_clock && clock_valid;
    v.corner_clock = clock && show_title;
    v.center_clock = clock && !show_title && !analog;
    v.analog_clock = clock && !show_title && analog;
    v.title = show_title && has_date;
    return v;
}

} // namespace esp_brookesia::apps::photos
