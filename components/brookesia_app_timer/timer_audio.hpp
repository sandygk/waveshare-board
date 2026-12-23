#pragma once

// Plays the Timer's chime (timer_chime.hpp) through the ES8311 codec and the speaker amplifier.
//
// Nothing is set up until the chime starts: the I2S channel (transmit only, about 2 KB of internal DMA
// RAM), the codec on the shared I2C bus and a small task (stack in PSRAM). When the chime stops, all of it
// is released again, so the Timer costs no audio memory while it counts.
//
// Call these from the LVGL task.

// Starts ringing; does nothing while it already rings.
void timer_chime_start(void);

// Asks the chime to stop: it fades out over 20 ms, and its task then releases the codec and I2S.
void timer_chime_stop(void);

// Called from a timer: frees a task that has finished. Returns true while a chime task exists.
bool timer_chime_poll(void);

// Stops the chime and waits (up to half a second) until everything is released. For closing the app.
void timer_chime_release(void);
