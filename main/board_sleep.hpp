#pragma once

#include "esp_brookesia.hpp"
#include "sleep_logic.hpp"

// The board's sleep is a full power off through the AXP2101, and what comes back at the next power on
// (sleep_logic.hpp has the rules).
//
// Before the power off: the app on screen closes the way close_on_home closes it (so the video buffers are
// freed), a set or paused Timer is saved in NVS with the keys' resting levels, Wi-Fi stops, the panel goes
// dark and to sleep, and the ES8311 codec to standby. Then the AXP2101's soft power off bit turns every
// output off. Middle (the AXP2101's power key) turns the board on again: a normal boot to the launcher,
// where a saved Timer then opens paused where it was.

// In app_main once NVS is up, before anything opens the Timer: reads the saved Timer and erases it from
// flash at once, and logs the reset reason.
void board_sleep_boot(void);

// After battery_start: logs what turned the AXP2101 on and off last (read only).
void board_sleep_log_power_on(void);

// The key whose press turned the board on: Middle after a power on (its press, if still held, does
// nothing else), WAKE_NONE after a reset.
int board_sleep_wake_source(void);

// The keys' resting levels saved at an earlier power off. False when none was ever saved.
bool board_sleep_resting_levels(int out[sleep_logic::KEY_COUNT]);

// The Timer saved before the power off, if any. take gives it once.
bool board_sleep_has_timer(void);
bool board_sleep_take_timer(sleep_logic::TimerSave *out);

// One line for the first frame after boot: how the board came on, for the "drawn at N ms" log.
const char *board_sleep_boot_text(void);

// Hibernate, after a day idle on USB power (screen_idle's hibernate callback; sleep_logic.hpp has why deep sleep):
// the same as board_sleep_start up to the power off, then the ESP32-S3's deep sleep instead, waking on Middle or
// Last (a boot that brings back the saved Timer), or on a timer every 15 minutes that checks VBUS.
void board_sleep_hibernate(esp_brookesia::systems::phone::Phone *phone, const char *why);

// First thing in app_main: after the hibernate timer woke the board, sleeps again at once while USB power is
// there, powers off when it is gone (the battery rule). Returns for every other boot, and when either fails.
void board_sleep_after_hibernate_timer(void);

// On the LVGL task, with every key at rest (screen_idle's sleep callback): takes the Timer, closes the app
// on screen, then a task of its own saves to flash, puts the devices into low power and powers off.
void board_sleep_start(esp_brookesia::systems::phone::Phone *phone, const char *why);
