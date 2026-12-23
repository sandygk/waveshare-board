#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "esp_brookesia.hpp"

// The launcher's folders (Clocks, Games, Tools) with a highlight the keys move (launcher_nav.hpp says how),
// drawn in LVGL over Brookesia's launcher, which stays installed but hidden: Brookesia still owns the apps, their
// ids, opening and closing; this only draws the tiles and sends Brookesia the app to start.

// With the LVGL lock held, after the apps are installed. apps: the registry names on the launcher in their order
// (LAUNCHER_APPS that were installed), ids: Brookesia's app id for each. False leaves Brookesia's launcher as it was.
bool launcher_folders_start(esp_brookesia::systems::phone::Phone *phone, const std::vector<std::string> &apps,
                            const std::vector<int> &ids);

// screen_idle's ScreenIdleConfig::launcher_keys: the keys as the launcher sees them, every 20 ms. While the
// launcher shows, this also puts the wallpaper back once the video buffers are free.
void launcher_folders_keys(void *ctx, bool on_launcher, const bool down[3], uint32_t now);

// The wallpaper (Night ridge, behind the folders) is drawn from a decode frame the video player lends while the
// launcher shows, so it costs no PSRAM of its own. Call this before opening an app any way other than from the
// folders (the saved Timer at power on): it gives the frame back so the app can borrow the video buffers.
void launcher_folders_before_app(void);
