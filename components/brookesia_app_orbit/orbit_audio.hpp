#pragma once

#include <cstddef>
#include <cstdint>

// Orbit Duet's sound on the board: the ES8311 codec (I2C 0x18 on the shared bus) fed over I2S (MCLK GPIO42, BCLK
// GPIO9, WS GPIO45, DOUT GPIO8) into the speaker amplifier (enable on GPIO46), as the Timer's chime. A task of its
// own (stack in PSRAM, priority 6) mixes the music, read from the SD card, with the jump and death sounds kept in
// the image (orbit_sound.hpp), so the LVGL task never waits on the card or the codec.
//
// The music is /sdcard/orbit/song.oda (tools/make_orbit_assets.py makes it from the original's song.mp3; it is
// Sandy's, kept out of git; tools/sd_upload.py put song.oda --dest orbit puts it on the card). Without it there
// is no music and nothing else changes; without the effects in the image (no media/orbit-duet next to the repo at
// build time) the flips and bursts are silent.
//
// Call these from the LVGL task.

constexpr const char *ORBIT_SONG_PATH = "/sdcard/orbit/song.oda";

// At the app's open: the effect clips (nullptr when the image has none) and the saved mute switch. Unmuted, the
// task starts and the music plays from its start.
void orbit_audio_open(const uint8_t *jump, size_t jump_len, const uint8_t *death, size_t death_len, bool muted);

// The sounds, at a pitch (1: as recorded). Nothing while muted.
void orbit_audio_jump(float pitch);
void orbit_audio_death(float pitch);

// Muting stops the task and the codec (the music keeps its place for the unmute).
void orbit_audio_set_muted(bool muted);

// From a timer: frees a task that has finished.
void orbit_audio_poll(void);

// Stops the sound and waits (up to a second) until the codec and the task are released. For closing the app.
void orbit_audio_close(void);
