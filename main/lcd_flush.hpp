#pragma once

#include "esp_lcd_types.h"
#include "lvgl.h"

bool lcd_flush_install(lv_display_t *disp);

// The panel LVGL draws to, known from the first frame on (nullptr before it).
esp_lcd_panel_handle_t lcd_flush_panel(void);

// Logs "<what> drawn at N ms since boot" once, when the next full frame has gone to the panel. what must
// stay valid.
void lcd_flush_log_next_frame(const char *what);

// On the LVGL task while it owns the panel (the control panel's ControlPanelConfig): one tick's sends make one frame
// in the timing log, from lcd_flush_frame_begin to lcd_flush_frame_end. Both sends go through the same draw call as
// LVGL's flushes, the control panel drawn over the rows (full width), and are false when they could not be sent (LVGL
// draws those rows then):
// - lcd_flush_send_sheet: rows [y, y + rows) that are all sheet: the painter draws every pixel, nothing is read.
// - lcd_flush_send_copy: rows [y, y + rows) of the app from the screen copy (lcd_flush_copy.hpp), which must hold
//   them: lcd_flush_copy_run says, from row y up to y1, where the run of rows it holds (or does not) ends.
void lcd_flush_frame_begin(void);
bool lcd_flush_send_sheet(int y, int rows);
int lcd_flush_copy_run(int y, int y1, bool *held);
bool lcd_flush_send_copy(int y, int rows);
void lcd_flush_frame_end(void);
