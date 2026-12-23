#pragma once

#include <cstddef>
#include <cstdint>

namespace esp_brookesia::apps::video {

// The player's big PSRAM buffers, the read slots and the decoder output frames, allocated once and kept
// for the life of the firmware. Allocated on every video open they needed six blocks of 128 to 450 KB
// each time, and LVGL, the overlay pictures and Brookesia's app snapshots allocate in the same PSRAM heap,
// so the blocks the last player freed were often taken or split by the time the next one started
// ("Not enough memory for decode buffers" with 1.6 MB free).
//
// Only the LVGL task uses it (player_start and player_stop), so it needs no lock.
template <int SLOTS, int OUTS>
class FramePool {
public:
    // Allocates every buffer that is still missing: alloc(bytes, align) returns a block or nullptr.
    // Buffers that did get allocated are kept when another one fails, so calling it again only asks for
    // the rest. True once all of them are there.
    template <typename Alloc>
    bool reserve(Alloc alloc, size_t slot_bytes, size_t out_bytes)
    {
        if (!_sized) {
            _slot_bytes = slot_bytes;
            _out_bytes = out_bytes;
            _sized = true;
        }
        for (int i = 0; i < SLOTS; i++) {
            if (_slots[i] == nullptr) {
                _slots[i] = (uint8_t *)alloc(_slot_bytes, 16);
            }
        }
        for (int i = 0; i < OUTS; i++) {
            if (_outs[i] == nullptr) {
                _outs[i] = (uint16_t *)alloc(_out_bytes, 64);
            }
        }
        return reserved();
    }

    bool reserved() const
    {
        for (int i = 0; i < SLOTS; i++) {
            if (_slots[i] == nullptr) {
                return false;
            }
        }
        for (int i = 0; i < OUTS; i++) {
            if (_outs[i] == nullptr) {
                return false;
            }
        }
        return _sized;
    }

    // Hands every buffer to one player. False when they are not all reserved, or while another player
    // still holds them (one whose tasks did not stop).
    bool acquire()
    {
        if (_in_use || !reserved()) {
            return false;
        }
        _in_use = true;
        return true;
    }

    void release()
    {
        _in_use = false;
    }

    bool in_use() const
    {
        return _in_use;
    }

    uint8_t *slot(int i) const
    {
        return _slots[i];
    }

    uint16_t *out(int i) const
    {
        return _outs[i];
    }

    size_t slot_bytes() const
    {
        return _slot_bytes;
    }

    size_t out_bytes() const
    {
        return _out_bytes;
    }

    size_t total_bytes() const
    {
        return SLOTS * _slot_bytes + OUTS * _out_bytes;
    }

private:
    uint8_t *_slots[SLOTS] = {};
    uint16_t *_outs[OUTS] = {};
    size_t _slot_bytes = 0;
    size_t _out_bytes = 0;
    bool _sized = false;
    bool _in_use = false;
};

} // namespace esp_brookesia::apps::video
