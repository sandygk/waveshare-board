#pragma once

#include "esp_err.h"

// Screen brightness, saved in NVS (display/bright) through settings_store and never below
// brightness_level::MIN_PERCENT.

// Boot, after the display is up and NVS is initialized: applies the saved level (100 % when none is saved).
esp_err_t display_brightness_apply_saved(void);

// Applies a level now (clamped), without saving it. For a slider while it is dragged. While the screen is
// off (display_brightness_set_screen_off) the level is kept and shows once the screen is on again.
void display_brightness_set(int percent);

// Records a level (clamped) without sending it, for a slider moved while another task owns the panel (the video
// player, Cameras): that task sends it with display_brightness_apply_pending before its next frame.
void display_brightness_set_later(int percent);

// Saves the level the screen has now. The write runs later on the esp_timer task (settings_store), so it is
// safe from the LVGL task.
void display_brightness_save(void);

// The level set in Settings, in percent. It stays the same while the screen is off.
int display_brightness_get(void);

// Turns the screen off (panel brightness 0) or back on at the level set in Settings. Only records the wish:
// the panel gets it from display_brightness_apply_pending, called by whoever owns the panel now.
void display_brightness_set_screen_off(bool off);

// True while the screen is off on its own (the wish above). Any task.
bool display_brightness_screen_off(void);

// Sends the level the panel should have when it differs from what it has. Call it only from the task that
// owns the panel: the LVGL task while LVGL draws, the video player's display task while a video plays.
void display_brightness_apply_pending(void);
