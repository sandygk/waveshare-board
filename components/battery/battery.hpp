#pragma once

#include "battery_logic.hpp"

// Reads the battery from the AXP2101 power chip on the shared I2C bus (0x34): the fuel gauge percentage,
// the battery voltage, USB power and the charger state, every BATTERY_POLL_MS from a small task with its stack in
// PSRAM. Each change of what the status bar shows is logged (tag "Battery").

constexpr int BATTERY_POLL_MS = 15000;

// Boot, after the BSP's I2C bus is up. Without the chip the status bar keeps its default and the log says why.
void battery_start(void);

// On the LVGL task (for example from an LVGL timer): true when the view changed since the last call,
// with the new one in *out.
bool battery_take_view(battery_logic::View *out);

// Any task: the last reading's view, without taking it from battery_take_view (the control panel's status row reads
// it while the status bar keeps its own changes). False before the first reading, with *out left as it was.
bool battery_view_now(battery_logic::View *out);

// Any task: true while the last reading had VBUS good (REG_STATUS1 bit 5: a charger or a computer, with or without
// a data link), so the idle rules use the USB rule. False before the first reading, and when the chip is missing.
bool battery_usb_power(void);

// Early at boot, before battery_start (a wake from hibernate, to check the power before anything else starts):
// opens the AXP2101 on the BSP's I2C bus and reads VBUS good now into *usb. False when the chip did not answer.
// battery_start and battery_power_off use the same device afterwards.
bool battery_read_usb_power_now(bool *usb);

// The AXP2101's power registers, read once for the boot log (nothing is written).
struct BatteryPowerStatus {
    uint8_t on_source = 0;   // REG_PWRON_STATUS
    uint8_t off_source = 0;  // REG_PWROFF_STATUS
    uint8_t off_enable = 0;  // REG_PWROFF_EN
    uint8_t levels = 0;      // REG_ONOFF_LEVEL
};

// After battery_start. False when the chip is not there or did not answer.
bool battery_read_power_status(BatteryPowerStatus *out);

// Powers the whole board off through the AXP2101 (its soft power off bit, battery_logic::power_off_value):
// only that bit is written, no rail or charger setting. Returns false when the write failed; when it
// worked, the power is gone a moment later and this does not come back in practice.
bool battery_power_off(void);
