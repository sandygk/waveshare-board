#pragma once

#include <cstdint>
#include "esp_codec_dev.h"

// The system volume (volume_level.hpp): one level for every sound on the board, set by the control panel's
// volume slider and kept in NVS (audio/volume) through settings_store.

// Boot, after NVS is up: reads the saved level (100 % when none is saved).
void system_volume_load(void);

// The level now, 0..100. Any task.
int system_volume_get(void);

// Sets the level at once without saving it (the slider while it is dragged). An app's sound that plays now
// follows it within one audio block (system_volume_apply). Any task.
void system_volume_set(int percent);

// Saves the level it has now, later on the esp_timer task (safe from the LVGL task).
void system_volume_save(void);

// Mutes every sound while on (the screen off on its own, screen_idle), without changing the level set: the codec
// gets 0 % and the speaker amplifier goes off, through system_volume_apply, within one audio block. Any task.
void system_volume_set_muted(bool muted);

// True while muted by system_volume_set_muted. Any task.
bool system_volume_muted(void);

// For an audio task with its codec open: sends the codec level for this app's own level (its 100 %) when the
// system level (or the mute) changed since *seen (start with *seen = SYSTEM_VOLUME_NOT_SENT, right after the codec opens), and
// at 0 % mutes the codec and turns the speaker amplifier (GPIO46) off; above 0 % unmutes and turns it on again.
// Call it once per audio block; it costs one atomic read when nothing changed. Returns the codec level it uses.
constexpr uint32_t SYSTEM_VOLUME_NOT_SENT = 0xFFFFFFFFu;
int system_volume_apply(esp_codec_dev_handle_t dev, int app_level, uint32_t *seen);
