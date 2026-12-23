#pragma once

#include "esp_brookesia.hpp"

// Closes every app that leaves the screen (home by the swipe up or a button), so no app
// waits in the background holding its memory, and opening one always starts it fresh. Call once with
// the LVGL lock held, after the phone has begun, and before launcher_folders_start (both check before each frame, this
// one first).
bool close_on_home_start(esp_brookesia::systems::phone::Phone *phone);
