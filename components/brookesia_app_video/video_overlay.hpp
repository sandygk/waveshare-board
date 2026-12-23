#pragma once

#include <cstddef>
#include <cstdint>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "overlay_blend.hpp"

namespace esp_brookesia::apps::video {

// Overlay pictures and a per row shade that the player draws onto each frame as it sends it to the
// panel. The LVGL task changes it; the player's display task reads it. Pictures live in PSRAM.
class Overlay {
public:
    static constexpr int MAX_IMAGES = 10;
    static constexpr int ROWS = 480;

    Overlay();
    ~Overlay();

    Overlay(const Overlay &) = delete;
    Overlay &operator=(const Overlay &) = delete;

    // Copies an LVGL ARGB8888 picture (B, G, R, A bytes) placed at (x, y) on the screen into slot id.
    // A slot keeps its block and redraws into it while the new picture fits, so the clock, caption and
    // settings pictures that change while a video plays allocate nothing after their first use.
    bool set_image(int id, const uint8_t *argb, int stride_bytes, int x, int y, int w, int h);
    // Copies a picture already in the overlay format (laid out by overlay_layout, spans filled) into slot
    // id. The copy is a few memcpy calls under the lock, so a picture drawn elsewhere (the Timer's ring,
    // drawn outside the lock) never holds up a frame. Like set_image, a slot keeps its block while it fits.
    bool copy_image(int id, const OverlayImage &src);
    // Copies n small pictures (each laid out by overlay_layout, spans filled) into slot id as one group
    // (overlay_group_layout): they show, hide and fade together and cost one block, not a slot each. Like
    // copy_image, the slot keeps its block while the group fits.
    bool copy_group(int id, const OverlayImage *src, int n);
    // Gives an empty slot a block of at least bytes now, so pictures of different sizes up to that (the
    // analog clock moves its box every minute) never allocate later. True when the slot has that room.
    bool reserve(int id, size_t bytes);
    // Gives slot id the bytes of slot owner's block from offset on (8 byte aligned), so pictures that never show
    // together need one block, not one each (Aerials: the corner clock and caption, the center clock, and the
    // analog clock's hands, marks and seconds all live in the middle clock's block, one group at a time). The
    // slot keeps that part while nothing else needs it: a picture copied into owner that reaches into the part,
    // another slot given an overlapping part, a new block for owner or clearing owner takes it back, and the
    // slot is then empty (it shows nothing until it gets a block again). Giving the part takes it from owner's
    // picture or another slot's part where they overlap. True when owner's block has the room. id must not be
    // owner.
    bool share(int owner, size_t offset, int id, size_t bytes);
    // The slot's block size (0 with none).
    size_t capacity(int id) const
    {
        return ((id >= 0) && (id < MAX_IMAGES)) ? _slots[id].capacity : 0;
    }
    // True while the slot holds a picture (it may be hidden).
    bool has_picture(int id) const
    {
        return (id >= 0) && (id < MAX_IMAGES) && (_slots[id].block != nullptr) &&
               ((_slots[id].group > 0) || (_slots[id].img.w > 0));
    }
    void clear_image(int id);
    void set_visible(int id, bool visible);
    // 0..32: scales the picture's alpha, for fades.
    void set_fade(int id, int fade);
    // ROWS values, 0..32: how much of the video stays in each screen row (32 everywhere is no shade).
    void set_row_keep(const uint8_t *keep);

    // Draws onto big endian pixels holding screen rows [sy, sy + rows), columns [sx, sx + sw).
    void compose(uint16_t *strip, int sx, int sy, int sw, int rows);

    // Lock timing, for the logs: the last copy_image's wait for the lock and time holding it, and the
    // longest any compose waited for the lock since the last call. Microseconds.
    struct LockStats {
        uint32_t copy_wait_us;
        uint32_t copy_hold_us;
        uint32_t compose_wait_max_us;
    };
    LockStats take_lock_stats();

private:
    struct Slot {
        OverlayImage img;
        int group = 0;  // pictures in the block when it holds a group (img unused), else 0
        void *block = nullptr;
        size_t capacity = 0;
        bool visible = false;
        int fade = OVERLAY_ALPHA_MAX;
        int lender = -1;       // the slot whose block this one shares (share), or -1 when the block is its own
        size_t offset = 0;     // where the shared part starts in the lender's block
        size_t used = 0;       // the bytes the picture in the block takes from its start
    };

    // With the lock held: the slots sharing owner's block that overlap its first used bytes (all of them when
    // used is SIZE_MAX) lose their part.
    void take_back_locked(int owner, size_t used);
    void free_own(void *old_block, int old_lender);

    Slot _slots[MAX_IMAGES];
    uint8_t _row_keep[ROWS];
    bool _shade = false;
    SemaphoreHandle_t _lock = nullptr;
    volatile uint32_t _copy_wait_us = 0;
    volatile uint32_t _copy_hold_us = 0;
    volatile uint32_t _compose_wait_max_us = 0;
};

} // namespace esp_brookesia::apps::video
