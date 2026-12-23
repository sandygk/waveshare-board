#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace esp_brookesia::apps::video {

constexpr int STRIP_LINE_CHOICES[] = {24, 16, 12, 8, 4, 2};

enum class StackPlace {
    NONE,
    PSRAM,
    INTERNAL,
};

template <typename TryAlloc>
uint16_t *alloc_strip(TryAlloc try_alloc, int width, int *lines)
{
    for (int choice : STRIP_LINE_CHOICES) {
        uint16_t *strip = try_alloc((size_t)width * choice * sizeof(uint16_t));
        if (strip != nullptr) {
            *lines = choice;
            return strip;
        }
    }
    *lines = 0;
    return nullptr;
}

// Internal RAM the display strip leaves for everything else while a video plays: the file read buffer
// (8 KB), Wi-Fi waking its PHY (esp_timer), lwIP and NVS. Without it the strip could take the last block
// and Wi-Fi power save aborted with ESP_ERR_NO_MEM a few seconds later.
constexpr size_t INTERNAL_RESERVE = 24 * 1024;

// Like alloc_strip, but a strip only counts when at least `reserve` bytes of internal RAM stay free after
// it. When no size leaves the reserve, the largest strip that fits at all is taken, so the player still
// starts.
template <typename TryAlloc, typename Free, typename FreeBytes>
uint16_t *alloc_strip_keeping(TryAlloc try_alloc, Free free_strip, FreeBytes free_bytes, int width, size_t reserve,
                              int *lines)
{
    for (int choice : STRIP_LINE_CHOICES) {
        uint16_t *strip = try_alloc((size_t)width * choice * sizeof(uint16_t));
        if (strip == nullptr) {
            continue;
        }
        if (free_bytes() >= reserve) {
            *lines = choice;
            return strip;
        }
        free_strip(strip);
    }
    return alloc_strip(try_alloc, width, lines);
}

inline int pause_band_rows(int strip_pixels, int box)
{
    int rows = std::min(box, strip_pixels / box) & ~1;
    return std::max(rows, 0);
}

template <typename Create>
StackPlace create_with_fallback(Create create)
{
    if (create(StackPlace::PSRAM)) {
        return StackPlace::PSRAM;
    }
    if (create(StackPlace::INTERNAL)) {
        return StackPlace::INTERNAL;
    }
    return StackPlace::NONE;
}

// The same, internal RAM first. For the display task: the panel driver builds its command parameters
// (CASET, RASET, MADCTL) on the caller's stack, and the SPI driver copies a parameter that is in PSRAM into
// a new internal DMA block for every transfer. With the stack in internal RAM a frame allocates nothing.
template <typename Create>
StackPlace create_internal_first(Create create)
{
    if (create(StackPlace::INTERNAL)) {
        return StackPlace::INTERNAL;
    }
    if (create(StackPlace::PSRAM)) {
        return StackPlace::PSRAM;
    }
    return StackPlace::NONE;
}

template <typename StartDecoder>
int start_decoders(int wanted, StartDecoder start)
{
    int started = 0;
    while ((started < wanted) && start(started)) {
        started++;
    }
    return started;
}

} // namespace esp_brookesia::apps::video
