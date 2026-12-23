#pragma once

#include <cstddef>
#include "aerials_analog.hpp"
#include "aerials_layout.hpp"
#include "overlay_blend.hpp"

namespace esp_brookesia::apps::aerials {

constexpr int ANALOG_MARKS_MOST_PICTURES = 60;
constexpr size_t ANALOG_MARKS_MOST_PIXEL_BYTES = 44008;
// The hands' largest box over the 12 hours (analog_shape_max_pixels, analog_shape_max_h), pinned so that no app
// lays out all 720 minutes when it opens or the analog mode first shows. test_analog checks them against the scan.
constexpr size_t ANALOG_SHAPE_MOST_PIXELS = 58080;
constexpr int ANALOG_SHAPE_MOST_H = 336;

constexpr size_t analog_marks_reserve_bytes(size_t header)
{
    return video::overlay_align8((size_t)ANALOG_MARKS_MOST_PICTURES * header) + ANALOG_MARKS_MOST_PIXEL_BYTES;
}

// Aerials' middle picture block for the largest hands: overlay_block_bytes of the largest box.
constexpr size_t analog_shape_reserve_bytes(void)
{
    return 3 * ANALOG_SHAPE_MOST_PIXELS + 4 * (size_t)ANALOG_SHAPE_MOST_H;
}

// Where the analog mode's pictures sit in the middle clock's block (reserved when Aerials opens): the hands from
// the start, then the marks group, then the seconds hand's group. The mode then takes no PSRAM of its own, so
// what else Aerials holds (the caption, the corner clock, the snapshot buffer) cannot leave it without room.
struct AnalogMiddleLayout {
    size_t marks_at;
    size_t seconds_at;
    size_t total;
};

constexpr AnalogMiddleLayout analog_middle_layout(size_t marks_bytes, size_t seconds_bytes)
{
    size_t marks_at = video::overlay_align8(analog_shape_reserve_bytes());
    size_t seconds_at = marks_at + video::overlay_align8(marks_bytes);
    return {marks_at, seconds_at, seconds_at + video::overlay_align8(seconds_bytes)};
}

// The pictures of the text modes in the same block: the corner clock from the start, then the caption. The text
// modes (clock and title, title only) never show with the center or analog clock, so Aerials keeps one block for
// whichever group shows, not a block per picture.
struct TextLayout {
    size_t clock_bytes;
    size_t caption_at;
    size_t caption_bytes;
    size_t total;
};

inline TextLayout text_layout(void)
{
    size_t clock = video::overlay_block_bytes(CLOCK_W, CLOCK_H);
    size_t caption = video::overlay_block_bytes(LAYOUT_SCREEN, CAPTION_H);
    size_t at = video::overlay_align8(clock);
    return {clock, at, caption, at + video::overlay_align8(caption)};
}

// The one block for the middle slot: the largest of the center clock, the analog clock's pictures and the text
// modes' pictures.
inline size_t shared_block_bytes(size_t marks_bytes, size_t seconds_bytes)
{
    size_t center = video::overlay_block_bytes(CENTER_W, CENTER_H);
    size_t analog = analog_middle_layout(marks_bytes, seconds_bytes).total;
    size_t text = text_layout().total;
    size_t most = (center > analog) ? center : analog;
    return (most > text) ? most : text;
}

struct AnalogMarksMost {
    int pictures = 0;
    size_t pixel_bytes = 0;
};

inline AnalogMarksMost analog_marks_most(AnalogGlyphLookup lookup, AnalogMarks *work)
{
    AnalogMarksMost most;
    for (int t = 0; t < 12 * 60; t++) {
        analog_marks(analog_face(t / 60, t % 60), lookup, work);
        size_t bytes = 0;
        for (int p = 0; p < work->count; p++) {
            bytes += video::overlay_align8(video::overlay_block_bytes(work->pic[p].box.w, work->pic[p].box.h));
        }
        most.pictures = (work->count > most.pictures) ? work->count : most.pictures;
        most.pixel_bytes = (bytes > most.pixel_bytes) ? bytes : most.pixel_bytes;
    }
    return most;
}

} // namespace esp_brookesia::apps::aerials
