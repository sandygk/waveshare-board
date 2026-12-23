#pragma once

#include "esp_brookesia.hpp"

// Keeps Brookesia's home bar off on the launcher, and in every app hides it and shows it for a while after a touch
// (home_bar_rule.hpp). Call once with the LVGL lock held, after the phone has begun.
bool home_bar_start(esp_brookesia::systems::phone::Phone *phone);
