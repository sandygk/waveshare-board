#pragma once

#include <cstdio>

namespace esp_brookesia::apps::aerials {

// The clocks' text: 12 hour time with no leading zero on the hour ("12:05", "9:30") and AM or PM.
struct ClockText {
    char hm[8];
    const char *ampm;
};

inline ClockText clock_text(int hour, int minute)
{
    ClockText t = {};
    int h12 = hour % 12;
    snprintf(t.hm, sizeof(t.hm), "%d:%02d", h12 ? h12 : 12, minute);
    t.ampm = (hour < 12) ? "AM" : "PM";
    return t;
}

} // namespace esp_brookesia::apps::aerials
