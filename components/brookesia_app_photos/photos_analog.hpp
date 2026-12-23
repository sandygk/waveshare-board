#pragma once

#include <cstddef>
#include <cstdint>
#include "aerials_analog.hpp"
#include "aerials_analog_slots.hpp"

namespace esp_brookesia::apps::photos {

// Album Clock's analog clock is Aerials Clock's (aerials_analog.hpp), shown over the photo in LVGL: the hour and
// minute hands and hub as two RGB565A8 images, the marks as one object that draws its small pictures (RGB565A8
// too), and the seconds hand as one object over the hands that draws its bands. It takes no new block: the
// pictures live in the video read slots Photos borrows.
//   slot 0: the file read slot; free between decodes, which run on the LVGL task as the drawing does, so it
//           holds the hands' coverage while they are drawn
//   slot 1: the top half of the hands
//   slot 2: the bottom half
//   slot 3: the marks (analog_marks_layout), then the seconds (analog_seconds_at)
constexpr int ANALOG_SLOT_COVERAGE = 0;
constexpr int ANALOG_SLOT_TOP = 1;
constexpr int ANALOG_SLOT_BOTTOM = 2;
constexpr int ANALOG_SLOT_MARKS = 3;
constexpr int ANALOG_SLOTS_NEEDED = 4;
constexpr int ANALOG_PIECES = 2;

using aerials::AnalogBox;

// The hands' box split into its top and bottom rows, one image each.
struct AnalogPieces {
    AnalogBox piece[ANALOG_PIECES];
};

inline AnalogPieces analog_pieces(const AnalogBox &b)
{
    int top = (b.h + 1) / 2;
    AnalogPieces p;
    p.piece[0] = {b.x, b.y, b.w, top};
    p.piece[1] = {b.x, b.y + top, b.w, b.h - top};
    return p;
}

constexpr size_t analog_align8(size_t n)
{
    return (n + 7) & ~(size_t)7;
}

// The marks slot: the AnalogMarks, then a header of `header` bytes per picture (the app's lv_image_dsc_t),
// then each picture, 8 byte aligned.
constexpr size_t ANALOG_MARKS_HEADERS_AT = analog_align8(sizeof(aerials::AnalogMarks));

inline size_t analog_marks_pictures_at(int count, size_t header)
{
    return ANALOG_MARKS_HEADERS_AT + analog_align8((size_t)count * header);
}

// The most of the marks slot any minute uses, from Aerials' pinned marks sizes (aerials_analog_slots.hpp; an
// Aerials picture takes more bytes than an Album Clock one, analog_picture_bytes), so the first analog draw does
// not lay out all 720 minutes first. test_analog checks it against every minute's real need.
constexpr size_t analog_marks_slot_bytes(size_t header)
{
    return ANALOG_MARKS_HEADERS_AT + aerials::analog_marks_reserve_bytes(header);
}

// The largest half of the hands' picture over the 12 hours, in bytes: the scan, and its pinned value
// (test_analog checks one against the other).
constexpr size_t ANALOG_PIECE_MOST_BYTES = 87120;

inline size_t analog_piece_max_bytes(void)
{
    size_t most = 0;
    for (int t = 0; t < 12 * 60; t++) {
        AnalogPieces p = analog_pieces(aerials::analog_shape_box(aerials::analog_face(t / 60, t % 60)));
        for (const AnalogBox &b : p.piece) {
            size_t bytes = aerials::analog_picture_bytes(b);
            most = (bytes > most) ? bytes : most;
        }
    }
    return most;
}

// The seconds after the marks in the marks slot (marks_bytes: analog_marks_slot_bytes): the AnalogSeconds, then
// a header of `header` bytes per band, then each band's picture, 8 byte aligned.
constexpr size_t analog_seconds_at(size_t marks_bytes)
{
    return analog_align8(marks_bytes);
}

constexpr size_t analog_seconds_headers_at(size_t marks_bytes)
{
    return analog_seconds_at(marks_bytes) + analog_align8(sizeof(aerials::AnalogSeconds));
}

inline size_t analog_seconds_pictures_at(size_t marks_bytes, int count, size_t header)
{
    return analog_seconds_headers_at(marks_bytes) + analog_align8((size_t)count * header);
}

// The most of the marks slot the seconds use after the marks, any second.
inline size_t analog_seconds_slot_bytes(size_t header)
{
    return analog_align8(sizeof(aerials::AnalogSeconds)) + aerials::analog_seconds_max_bytes(header,
            aerials::analog_picture_bytes);
}

// True when the lent slots hold every minute's and second's pictures (marks_bytes: analog_marks_slot_bytes,
// seconds_bytes: analog_seconds_slot_bytes), from the pinned sizes: no scan.
constexpr bool analog_fits(int slot_count, size_t slot_bytes, size_t marks_bytes, size_t seconds_bytes)
{
    return (slot_count >= ANALOG_SLOTS_NEEDED) && (aerials::ANALOG_SHAPE_MOST_PIXELS <= slot_bytes) &&
           (analog_seconds_at(marks_bytes) + seconds_bytes <= slot_bytes) && (ANALOG_PIECE_MOST_BYTES <= slot_bytes);
}

} // namespace esp_brookesia::apps::photos
