#pragma once

// Watches how much of the LVGL task's stack is left. Call from code that runs on the LVGL task.

// Starts a 1 s LVGL timer that logs a line each time the LVGL task's free stack reaches a new low.
// Call with the LVGL lock held.
void stack_watch_start(void);

// Logs the LVGL task's lowest free stack so far, with what just happened. Only logs on the LVGL task.
void stack_watch_note(const char *when);
