#pragma once

#include <cstdint>
#include "lvgl.h"

// The pull down control panel (Sandy's pick, 2026-12-04: option 1 on the Bench page control-panel, the drop sheet,
// with no mute button): a finger that goes down in the top 24 px of any screen pulls a sheet down with the system
// volume and the screen brightness, and over them the time and the battery as the launcher's status bar shows them. The rules are in panel_gesture.hpp (touch), panel_levels.hpp (values, saving,
// the dim) and panel_paint.hpp (the look); this file is the board's side.
//
// How it reaches the screen: every row sent to the panel goes through main/lcd_flush.cpp's draw call (LVGL's
// flushes, the video player's display strip, still frames and the Cameras view alike), which runs
// control_panel_compose over it. While LVGL owns the panel, each tick sends what changed (panel_paint.hpp,
// send_plan): the sheet's own rows painted whole, and the rows that show the app (all of them under the sheet when
// the dim's level changed, the round corners, rows it uncovered) from the flush's copy of the screen as LVGL last sent
// it, or through LVGL where the copy does not hold them; a task that owns the panel itself (the video player,
// Cameras) asks control_panel_take_repaint.

struct ControlPanelConfig {
    // The app on screen now (Brookesia's active app id, -1 for the launcher); a change closes the sheet at once.
    int (*app_now)(void *ctx) = nullptr;
    void *ctx = nullptr;
    // While LVGL owns the panel (main/lcd_flush.cpp), through the display's draw call, which draws the panel over the
    // rows (full width); false when they could not be sent: LVGL draws them.
    // send_sheet: rows [y, y + rows) that are all sheet (the painter draws every pixel).
    bool (*send_sheet)(int y, int rows) = nullptr;
    // copy_run: from row y up to y1, where the run of rows the screen copy holds (*held), or does not, ends.
    int (*copy_run)(int y, int y1, bool *held) = nullptr;
    // send_copy: rows [y, y + rows) of the app from the screen copy.
    bool (*send_copy)(int y, int rows) = nullptr;
    // Around one tick's rows (the sheet's own and those LVGL draws), for the per frame timing log line.
    void (*frame_begin)(void) = nullptr;
    void (*frame_end)(void) = nullptr;
};

// With the LVGL lock held, after screen_idle_start (this wraps the touch read it set, so a touch on the panel still
// counts as activity and the touch that turns the screen on stays swallowed).
bool control_panel_start(lv_display_t *disp, const ControlPanelConfig &config);

// Any task: draws the panel over rows [y, y + h) and columns [x, x + w) of px (big endian RGB565, w px a row) on
// their way to the panel. Returns at once while the panel is closed.
void control_panel_compose(uint16_t *px, int x, int y, int w, int h);

// Any task: the same as copying rows [y, y + h) and columns [x, x + w) of src (the screen copy) into px and drawing
// the panel over them, in one pass over the rows under the sheet (they are darkened on their way).
void control_panel_compose_from(uint16_t *px, const uint16_t *src, int x, int y, int w, int h);

// For the task that owns the panel while LVGL's flushes are off: true when the panel changed since *seen (start with
// 0), and *rows gets how many rows from the top must be sent again (down to the last row the dim reached or left).
bool control_panel_take_repaint(uint32_t *seen, int *rows);

// Any task: true while the panel draws anything (the sheet or the dim), so an owner of the panel polls its repaint
// often enough for the slide (Cameras).
bool control_panel_drawn(void);

// On the LVGL task. True while the sheet is on screen or being pulled: Orbit Duet and Poker pause.
bool control_panel_shown(void);

// On the LVGL task. Poker before its first frame: the panel cannot open.
void control_panel_block(bool blocked);

// On the LVGL task. An app whose own light the brightness slider moves while it is open (the Flashlight: 50 to
// 100 %, never saved). nullptr gives the slider back to the system brightness (20 to 100 %, saved on release, as
// Settings' slider).
struct ControlPanelBrightness {
    int min_percent;
    int max_percent;
    int (*get)(void);
    void (*set)(int percent);
};
void control_panel_set_brightness(const ControlPanelBrightness *target);

// On the LVGL task. Called each time the sheet closes (Settings shows the brightness the panel set). nullptr: none.
void control_panel_on_close(void (*cb)(void));
