#pragma once

#include <cstddef>
#include <cstdint>
#include "lvgl.h"
#include "still_frame.hpp"

namespace esp_brookesia::apps::video {

class Overlay;

struct ClipInfo {
    const char *path = nullptr;
    const uint8_t *data = nullptr;
    size_t len = 0;
    bool loop = true;       // false: play once, then player_ended() turns true
    bool show_fps = true;   // draw the measured frame rate in the top right corner
};

// Allocates the player's read slots and decode frames (about 1.4 MB of PSRAM) once, for the life of the
// firmware, so later starts need no big allocation. Call it early at boot while PSRAM is in one piece;
// player_start() calls it too and only allocates what is still missing. True once they are all there.
bool player_reserve_memory(void);

// The reserved buffers lent to an app that shows still pictures while no video plays (Photos): the two
// decode frames (each the screen size in RGB565) and the read slots. The app that borrows them must give
// them back with player_return_buffers() before it closes; until then player_start() fails.
struct LentBuffers {
    uint16_t *frames[2];
    size_t frame_bytes;
    uint8_t *slots[4];
    int slot_count;
    size_t slot_bytes;
};
// False while a player (or one whose tasks did not stop yet) holds them, or when they could not be
// reserved. Allocates nothing that player_reserve_memory() did not already keep.
bool player_lend_buffers(LentBuffers *out);
void player_return_buffers(void);

// Decodes a baseline JPEG of exactly w x h into out in LVGL's RGB565 byte order (for an lv_image), on the calling
// task. jpeg must be in RAM (PSRAM is fine: a lent read slot). False for another size, a bad file or a short out.
bool player_decode_jpeg_lvgl(const uint8_t *jpeg, size_t len, uint16_t *out, size_t out_bytes, int w, int h);

// Puts one full screen picture on the panel at once, through the display path a video uses, while no player
// runs: for an app that draws still pictures with LVGL (Album Clock), whose own redraw of the whole screen goes
// out in 50 row strips over about 100 ms and shows as a wipe from top to bottom. LVGL's flushes stop, px goes
// to the panel top to bottom through the display strip with nothing in between, and LVGL gets the panel back
// without the full redraw that hand back asks for (still_frame.hpp), so the caller's LVGL screen must already
// show what px holds. px is the screen size in LVGL's RGB565 byte order. The strip is taken from internal RAM
// only while the still goes out. On the LVGL task. panel_us gets the time this took, rows_us the time from
// the first row's blit to the last one's (how long the picture takes to land on the panel). False when a
// player runs, there is no internal RAM for the strip or the display could not be taken over (nothing was
// sent), or a blit failed.
bool player_show_still(lv_display_t *disp, const uint16_t *px, int64_t *panel_us, int64_t *rows_us);

// Like player_show_still, with the picture moved by (ox, oy) px (Orbit Duet's camera shake): the screen's (x, y)
// shows px's (x - ox, y - oy), black where that falls off the picture. Only the given windows of the screen are
// sent (each with even edges, as the panel needs), or the whole screen when rects is null. LVGL's screen must
// already show the same thing there, as for player_show_still.
bool player_show_still_shifted(lv_display_t *disp, const uint16_t *px, int ox, int oy, const StillRect *rects, int count,
                               int64_t *panel_us, int64_t *rows_us);

bool player_start(lv_display_t *disp, const ClipInfo &clip, char *error, size_t error_len);
void player_stop(void);
bool player_running(void);
void player_toggle_pause(void);

// Switches the running player to another file of the same frame size without stopping it. Frames of
// the old file that are still on their way are dropped. Returns false when no player runs.
bool player_switch(const char *path);

// True from player_switch() until the first frame of the new file is on the screen.
bool player_switch_pending(void);

// True when a play once file has shown its last frame, or the file from player_switch() did not open.
bool player_ended(void);
// True when the last player_switch() file could not be opened.
bool player_open_failed(void);

// True while the player has this file open (paths compared without case, as FAT does). Any task.
bool player_uses_file(const char *path);

// Drawn onto every frame while set (nullptr removes it). The overlay must outlive its use here.
void player_set_overlay(Overlay *overlay);

} // namespace esp_brookesia::apps::video
