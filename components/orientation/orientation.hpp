#pragma once

#include "lvgl.h"
#include "orientation_filter.hpp"

// Follows how the board is held while Album Clock, Aerials Clock or the Timer is open (app_rotates in
// orientation_filter.hpp); the launcher, its folders and every other app stay in the normal orientation. An
// accelerometer on the shared I2C bus picks the rotation, the CO5300 turns the picture in hardware (MADCTL,
// so drawing costs the same in every orientation), and touch points are turned to match. A turn waits for
// the finger to lift and comes at most once a second (TurnGate in orientation_filter.hpp).

// Boot: scans the I2C bus (log tag "I2C scan"), looks for a QMI8658 (0x6B, 0x6A) or a QMA7981 (0x12),
// and starts a small sensor task if one answers. Without one the rotation stays fixed and the log says why.
void orientation_start(void);

// With the LVGL lock held, after the display and touch are up: wraps the touch read so points follow the
// rotation, and starts the LVGL timer that applies a new rotation while LVGL owns the panel.
void orientation_lvgl_start(lv_display_t *disp);

// Holds the screen in rotation r, whatever the board's position, until
// orientation_unlock: an app whose on screen labels must line up with the physical keys (Poker). The turn
// comes at once when nothing touches the glass, else as soon as the finger lifts. On the LVGL task.
void orientation_lock(orientation::Rotation r);
void orientation_unlock(void);

// Whether what is on screen now turns with the board (main.cpp passes app_rotates of the open app). A change
// turns the screen at once, without the turn gate's waits (still never under a finger: then as soon as it
// lifts), so leaving one of the three apps puts the launcher back in the normal orientation straight away.
// Starts false (the launcher). On the LVGL task.
void orientation_set_screen_rotates(bool rotates);

bool orientation_available(void);

// The rotation the panel uses now.
orientation::Rotation orientation_current(void);

// For a task that owns the panel (the video player while LVGL's flushes are off): applies a pending
// rotation and returns true when it changed, so the caller repaints the whole screen.
bool orientation_apply_from_owner(void);
