#pragma once

#include <cstddef>
#include <cstdint>

// Small settings in NVS, written from the esp_timer task rather than the caller's.
//
// The LVGL task's stack is in PSRAM. An NVS write can turn the cache off for the flash erase or write
// (when any flash page is mapped), and ESP-IDF asserts that the task doing it has its stack in internal
// RAM. So settings changed by a tap are handed to the esp_timer task, whose stack is internal.

// Reads a value; def when it is not there or NVS cannot be opened.
uint8_t settings_get_u8(const char *ns, const char *key, uint8_t def);

// Saves a value soon (within a few milliseconds) on the esp_timer task. ns and key must stay valid (string
// literals). A later save of the same key before the write replaces the value.
void settings_save_u8_later(const char *ns, const char *key, uint8_t value);

// The longest string a setting holds, with its terminator.
constexpr size_t SETTINGS_STR_MAX = 128;

// Reads a string into out (len bytes, terminator included); "" when it is not there, does not fit or NVS
// cannot be opened.
void settings_get_str(const char *ns, const char *key, char *out, size_t len);

// Saves a string soon on the esp_timer task, like settings_save_u8_later; "" removes the key. The value is
// copied. False when it is SETTINGS_STR_MAX bytes or longer, or too many strings wait to be saved.
bool settings_save_str_later(const char *ns, const char *key, const char *value);
