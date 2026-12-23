#pragma once

#include "lvgl.h"
#include "screen_idle_logic.hpp"
#include "sleep_logic.hpp"

// Watches for no touch and no key on the quiet screens (screen_idle_logic.hpp has the list and the rules), and for a
// short press of Middle in Settings. The power decides what idle does (usb_power, the AXP2101's VBUS good bit):
// - On battery, after 5 minutes (or at Middle) the screen darkens at once and the sleep callback takes over
//   (main/board_sleep.cpp powers the board off through the AXP2101).
// - On USB power (any charger), after 10 minutes (or at Middle) only the screen turns off (panel brightness 0
//   through display_brightness) and every sound is muted (system_volume); the board keeps running, Wi-Fi and USB
//   too. After a day idle the hibernate callback takes over (main/board_sleep.cpp: deep sleep).
// Without a sleep callback, idle only turns the screen off, on either power. The first touch or key turns the screen
// and the sound on again and does nothing else.

struct ScreenIdleConfig {
    // What is on screen now, asked on the LVGL task.
    screen_idle::Screen (*screen_now)(void *ctx) = nullptr;
    // Optional: true while something off screen is in use (an SD upload over USB); it counts as input.
    bool (*busy)(void *ctx) = nullptr;
    // Optional: puts the board to sleep, on the LVGL task. why is "after idle" or "after Middle". Called
    // once, with every key at rest and the screen already dark; input is ignored from then on.
    void (*sleep)(void *ctx, const char *why) = nullptr;
    // Optional: true while the board has external power (the AXP2101's VBUS good bit: a charger or a computer);
    // asked every poll on the LVGL task, so it must be cheap. Without it the battery rule always applies.
    bool (*usb_power)(void *ctx) = nullptr;
    // Optional: hibernates the board after a day idle on USB power, on the LVGL task, called like sleep. Without
    // it the screen just stays off on USB.
    void (*hibernate)(void *ctx, const char *why) = nullptr;
    void *ctx = nullptr;
    // After a power on: the key that turned the board on (sleep_logic::MIDDLE, or WAKE_NONE), whose press
    // and release are swallowed, and the keys' resting levels saved at an earlier power off.
    int wake_source = sleep_logic::WAKE_NONE;
    bool resting_known = false;
    int resting[sleep_logic::KEY_COUNT] = {1, 1, 1};
    // Optional: the keys as the launcher sees them, every poll (20 ms) on the LVGL task: on_launcher is true
    // while no app is open, and down holds First, Middle and Last after the wake and control panel filters
    // (all up elsewhere). The launcher's folders and highlight (main/launcher_folders.cpp) read them here.
    void (*launcher_keys)(void *ctx, bool on_launcher, const bool down[sleep_logic::KEY_COUNT], uint32_t now) = nullptr;
};

// With the LVGL lock held, after orientation_lvgl_start (this wraps the touch read it set). Wraps the
// touch read, sets up the keys and starts the LVGL timer that watches the screen and the keys.
bool screen_idle_start(lv_display_t *disp, const ScreenIdleConfig &config);

// For an app that reads the keys itself (the Timer), on the LVGL task: pass each debounced key level
// through here and act on the level it returns. The key that turns the screen on reads as up until it is
// released. gpio is the key's GPIO number (0, 16 or 18); other numbers pass through.
bool screen_idle_key_level(int gpio, bool down);

// True once the screen has gone dark (or the board is going to sleep) and until a touch or key turns it on.
// For an app that must end what it is doing then (Orbit Duet ends its run). On the LVGL task.
bool screen_idle_screen_off(void);

// True while the key that turned the board (or the screen) on is still held. On the LVGL task.
bool screen_idle_wake_key_held(void);

// The control panel (components/control_panel), on the LVGL task: shown while any of its sheet is on screen. While
// it is, every key reads as up to the apps (screen_idle_key_level, and the launcher's and Settings' keys here) from
// its press until its release, so Middle neither sleeps nor acts in the app, and the release of a Middle press
// calls close. close must stay valid.
void screen_idle_set_panel(bool shown, void (*close)(void));
