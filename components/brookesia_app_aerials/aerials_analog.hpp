#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "aerials_text.hpp"

namespace esp_brookesia::apps::aerials {

// The analog clock mode of Aerials Clock (over the video) and Album Clock (over the photos), one drawing for
// both, without LVGL. Sandy's design is the Bench page clock-mockup ("Hand numbers" marks as lines, outside,
// minute divisions on, plain hands, numbers merge when close) at 320 px; the board is 480 px, so every size
// below is the mockup's times ANALOG_SCALE.
//   - A rounded square ring near the edge with 60 places on it, spread evenly along its length from top center,
//     clockwise. Every fifth place is one of the 12 marks, a short white tick across the ring (along the ring's
//     normal, so it points to the center at 12, 3, 6 and 9), the others the 48 minute division dots.
//   - The place the minute hand points to shows the minute (no leading zero) in place of its tick or dot. The
//     hour's mark (the floor of the hour) shows the hour number in place of its tick.
//   - A number whose ink would cross the safe rounded square near the screen's edge moves toward the center
//     until it fits. When the two numbers' ink would overlap, one "H:MM" label shows instead, at the middle of
//     their two places (fitted the same way); they split again once they no longer overlap.
//   - Plain white hour and minute hands with round ends from the center, and a white hub on top. The hour moves
//     on with the minutes. The minute hand stops MINUTE_HAND_GAP short of the ring where the ring is closer than
//     its length.
//   - A thin straight white seconds hand on top of them, with a tail SECOND_HAND_TAIL of its length behind the
//     center and a small white cap on top, ticking once a second. It shows no number and hides no mark.
//   - A tick or dot near a number fades (MARK_FADE_NEAR, MARK_FADE_FAR), with its shadow. Everything else is full
//     opacity white; the shadow is one for all the hands and the hub together and one for the marks, as the
//     text's (aerials_text.hpp).
//
// Each hand is a list of parts (line, disc), so another hand is another part. The hour and minute hands
// and the hub (the shape) change once a minute; the seconds hand and its cap (the seconds) every second. The
// seconds are a few small pictures (bands of rows, each trimmed to its ink) drawn over the shape's picture, their
// pixels worked out so that the two together look as one shape with one shadow (analog_seconds_pixels): the
// seconds hand's shadow never darkens the other hands, so a second's redraw touches only the seconds.
//
// What both apps take from here: the face for a time (analog_face), the shape (analog_shape_box,
// analog_shape_coverage), the seconds (analog_seconds_bands, analog_seconds_pixels), the marks as small pictures
// (analog_marks, analog_mark_coverage), and analog_finish for the shadow. test_analog checks the geometry;
// test_photos draws the host renders.
constexpr float ANALOG_SCALE = 1.5f;

constexpr float analog_px(float mockup_px)
{
    return mockup_px * ANALOG_SCALE;
}

constexpr float ANALOG_CX = TEXT_SCREEN / 2.0f;
constexpr float ANALOG_CY = TEXT_SCREEN / 2.0f;

// The ring and what sits on it.
constexpr float MARK_INSET = analog_px(23.0f);
constexpr float MARK_CORNER_R = analog_px(56.0f);
constexpr int RING_PLACES = 60;
constexpr int MARK_COUNT = 12;
constexpr float TICK_LEN = analog_px(14.0f);  // end to end of the line, centered on the ring; round caps add W / 2
constexpr float TICK_W = analog_px(2.2f);
constexpr float DIVISION_DOT_R = analog_px(1.2f);
// A tick or dot near a number fades: within MARK_FADE_NEAR of a number's ink it shows at MARK_FADE_OPA, and from
// there to MARK_FADE_FAR it eases back to full (smoothstep), so the number reads clear of the ring.
constexpr float MARK_FADE_NEAR = analog_px(4.0f);
constexpr float MARK_FADE_FAR = analog_px(10.0f);
constexpr float MARK_FADE_OPA = 0.25f;

// The numbers: 26 px semi bold in the mockup is 39 px; Lato SemiBold 39 (digits and the colon).
constexpr TextFont ANALOG_NUMBER_FONT = TextFont::ANALOG_39;
constexpr float NUMBER_FONT_PX = analog_px(26.0f);

// The hands.
constexpr float HOUR_HAND_W = analog_px(5.0f);
constexpr float HOUR_HAND_LEN = analog_px(95.0f);
constexpr float MINUTE_HAND_W = analog_px(3.75f);
constexpr float MINUTE_HAND_LEN = analog_px(120.0f);
constexpr float MINUTE_HAND_GAP = analog_px(12.0f);
constexpr float HUB_R = analog_px(5.0f);
// The seconds hand: a straight line with round ends, its tail SECOND_HAND_TAIL of its length, and a cap on top.
constexpr float SECOND_HAND_W = analog_px(1.7f);
constexpr float SECOND_HAND_LEN = analog_px(114.0f);
constexpr float SECOND_HAND_TAIL = 0.25f;
constexpr float SECOND_CAP_R = HUB_R * 0.6f;

// The safe rounded square every number's ink stays inside.
constexpr float SAFE_INSET = analog_px(6.0f);
constexpr float SAFE_CORNER_R = analog_px(48.0f);

static_assert(SHADOW_DX >= 0 && SHADOW_DY >= 0 && (SHADOW_DX + SHADOW_DY) > 0,
              "analog_finish reads the shadow from pixels before the one it writes");

struct AnalogPoint {
    float x;
    float y;
};

inline float analog_clamp01(float v)
{
    return (v < 0.0f) ? 0.0f : ((v > 1.0f) ? 1.0f : v);
}

// A gray 0..255 as native RGB565.
inline uint16_t analog_gray565(int g)
{
    g = (g < 0) ? 0 : ((g > 255) ? 255 : g);
    return (uint16_t)(((g >> 3) << 11) | ((g >> 2) << 5) | (g >> 3));
}

inline float analog_dist(AnalogPoint a, AnalogPoint b)
{
    return hypotf(a.x - b.x, a.y - b.y);
}

/* ---------- the ring ---------- */

constexpr float MARK_SIDE = TEXT_SCREEN - 2.0f * MARK_INSET;          // the square's side
constexpr float MARK_STRAIGHT = MARK_SIDE - 2.0f * MARK_CORNER_R;     // the straight part of a side
constexpr float MARK_ARC = 3.14159265358979f * MARK_CORNER_R / 2.0f;  // one rounded corner
constexpr float MARK_RING_LENGTH = 4.0f * (MARK_STRAIGHT + MARK_ARC);

// The point at fraction t (0..1) of the ring's length, from top center, clockwise (y down).
inline AnalogPoint mark_ring_point(float t)
{
    t -= floorf(t);
    float d = t * MARK_RING_LENGTH;
    const float lo = MARK_INSET;
    const float hi = TEXT_SCREEN - MARK_INSET;
    const float r = MARK_CORNER_R;
    // From top center: half a side, a corner, a side, and so on, back to top center.
    struct Seg {
        bool arc;
        AnalogPoint a;  // line start, or the arc's center
        AnalogPoint b;  // line end, or the arc's start angle in degrees in b.x
        float len;
    };
    const Seg segs[] = {
        {false, {ANALOG_CX, lo}, {hi - r, lo}, MARK_STRAIGHT / 2.0f},
        {true, {hi - r, lo + r}, {-90.0f, 0.0f}, MARK_ARC},
        {false, {hi, lo + r}, {hi, hi - r}, MARK_STRAIGHT},
        {true, {hi - r, hi - r}, {0.0f, 0.0f}, MARK_ARC},
        {false, {hi - r, hi}, {lo + r, hi}, MARK_STRAIGHT},
        {true, {lo + r, hi - r}, {90.0f, 0.0f}, MARK_ARC},
        {false, {lo, hi - r}, {lo, lo + r}, MARK_STRAIGHT},
        {true, {lo + r, lo + r}, {180.0f, 0.0f}, MARK_ARC},
        {false, {lo + r, lo}, {ANALOG_CX, lo}, MARK_STRAIGHT / 2.0f},
    };
    for (const Seg &s : segs) {
        if ((d <= s.len) || (&s == &segs[8])) {
            float f = (s.len > 0.0f) ? analog_clamp01(d / s.len) : 0.0f;
            if (!s.arc) {
                return {s.a.x + (s.b.x - s.a.x) * f, s.a.y + (s.b.y - s.a.y) * f};
            }
            float ang = (s.b.x + 90.0f * f) * 3.14159265358979f / 180.0f;
            return {s.a.x + r * cosf(ang), s.a.y + r * sinf(ang)};
        }
        d -= s.len;
    }
    return {ANALOG_CX, lo};
}

// Place i of the 60 (0 at 12, 15 at 3 o'clock).
inline AnalogPoint ring_place_point(int i)
{
    return mark_ring_point((float)i / RING_PLACES);
}

// Mark k (0 at 12, 3 at 3 o'clock) is place 5k.
inline AnalogPoint mark_point(int k)
{
    return ring_place_point(k * (RING_PLACES / MARK_COUNT));
}

inline bool ring_place_is_mark(int i)
{
    return (i % (RING_PLACES / MARK_COUNT)) == 0;
}

// The ring's outward normal at p (a point on it): away from the nearest point of the square the corners' centers
// make, so it is straight out on a side and along the radius on a corner.
inline AnalogPoint mark_ring_normal(AnalogPoint p)
{
    const float lo = MARK_INSET + MARK_CORNER_R;
    const float hi = TEXT_SCREEN - MARK_INSET - MARK_CORNER_R;
    float qx = fminf(fmaxf(p.x, lo), hi);
    float qy = fminf(fmaxf(p.y, lo), hi);
    float d = hypotf(p.x - qx, p.y - qy);
    return (d > 0.0f) ? AnalogPoint{(p.x - qx) / d, (p.y - qy) / d} : AnalogPoint{0.0f, -1.0f};
}

// Mark k's tick: a line from a to b across the ring, TICK_LEN long, centered on the ring.
struct AnalogTick {
    AnalogPoint a;
    AnalogPoint b;
};

inline AnalogTick ring_tick(int i)
{
    AnalogPoint p = ring_place_point(i);
    AnalogPoint n = mark_ring_normal(p);
    const float h = TICK_LEN / 2.0f;
    return {{p.x - n.x * h, p.y - n.y * h}, {p.x + n.x * h, p.y + n.y * h}};
}

// How far the ring is from the center in the direction turn (a fraction of a turn from 12, clockwise).
inline float mark_ring_reach(float turn)
{
    float a = turn * 2.0f * 3.14159265358979f;
    float ux = fabsf(sinf(a));
    float uy = fabsf(cosf(a));
    const float half = TEXT_SCREEN / 2.0f - MARK_INSET;  // center to a side
    const float inner = half - MARK_CORNER_R;            // center to a corner's center, along x and y
    // On a straight side.
    if ((ux > 0.0f) && (half / ux * uy <= inner)) {
        return half / ux;
    }
    if ((uy > 0.0f) && (half / uy * ux <= inner)) {
        return half / uy;
    }
    // On a corner: |t * u - (inner, inner)| = MARK_CORNER_R.
    float s = ux + uy;
    return inner * s + sqrtf(inner * inner * s * s - 2.0f * inner * inner + MARK_CORNER_R * MARK_CORNER_R);
}

// Whether p is inside the safe rounded square (on its line counts).
inline bool analog_in_safe(AnalogPoint p)
{
    const float half = TEXT_SCREEN / 2.0f - SAFE_INSET;
    float ax = fabsf(p.x - ANALOG_CX);
    float ay = fabsf(p.y - ANALOG_CY);
    if ((ax > half) || (ay > half)) {
        return false;
    }
    float dx = fmaxf(ax - (half - SAFE_CORNER_R), 0.0f);
    float dy = fmaxf(ay - (half - SAFE_CORNER_R), 0.0f);
    return hypotf(dx, dy) <= SAFE_CORNER_R;
}

/* ---------- the time ---------- */

// Fractions of a turn from 12, clockwise. The hour moves on with the minutes: 10:30 is halfway from 10 to 11.
inline float analog_hour_turn(int hour, int minute)
{
    return ((hour % 12) + minute / 60.0f) / 12.0f;
}

inline float analog_minute_turn(int minute)
{
    return minute / 60.0f;
}

inline AnalogPoint analog_on_circle(float turn, float r)
{
    float a = turn * 2.0f * 3.14159265358979f;
    return {ANALOG_CX + r * sinf(a), ANALOG_CY - r * cosf(a)};
}

// 1 to 12 from a 0 to 23 hour.
inline int analog_hour_number(int hour)
{
    int h = hour % 12;
    return (h == 0) ? 12 : h;
}

// The minute hand's length in the direction turn: its full length, or MINUTE_HAND_GAP short of the ring.
inline float analog_minute_hand_len(float turn)
{
    return fminf(MINUTE_HAND_LEN, mark_ring_reach(turn) - MINUTE_HAND_GAP);
}

constexpr int ANALOG_NUMBERS = 2;  // the hour, then the minute

// One part of a hand, all in white: a line with round ends (from pt[0] to pt[1], size wide) or a disc (centered
// on pt[0], size the radius).
enum class AnalogPartKind : uint8_t {
    LINE,
    DISC,
};

struct AnalogPart {
    AnalogPartKind kind = AnalogPartKind::DISC;
    AnalogPoint pt[2] = {};
    float size = 0.0f;
};

// A straight hand pointing at turn: a line w wide with round ends, from tail * len behind the center to len out.
inline AnalogPart analog_straight_hand(float turn, float len, float w, float tail)
{
    float a = turn * 2.0f * 3.14159265358979f;
    AnalogPoint u = {sinf(a), -cosf(a)};
    AnalogPart p;
    p.kind = AnalogPartKind::LINE;
    p.pt[0] = {ANALOG_CX - u.x * tail * len, ANALOG_CY - u.y * tail * len};
    p.pt[1] = {ANALOG_CX + u.x * len, ANALOG_CY + u.y * len};
    p.size = w;
    return p;
}

inline AnalogPart analog_disc_part(AnalogPoint c, float r)
{
    AnalogPart p;
    p.kind = AnalogPartKind::DISC;
    p.pt[0] = c;
    p.size = r;
    return p;
}

// The shape (once a minute): the minute hand, the hour hand and the hub on top. The seconds (every second): the
// seconds hand and its cap on top. A new hand is one more part in either list.
constexpr int ANALOG_SHAPE_PARTS = 3;
constexpr int ANALOG_SECONDS_PARTS = 2;

struct AnalogFace {
    AnalogPoint hour_end;      // where the hour hand ends (the middle of its round end)
    AnalogPoint minute_end;
    AnalogPoint second_end;
    int hour_place;            // the hour's mark (the floor of the hour): its number shows there, not its tick
    int minute_place;          // the place the minute hand points to: its number shows there, not its tick or dot
    AnalogPoint number_want[ANALOG_NUMBERS];  // where each number would be centered, before it is fitted in
    char number_text[ANALOG_NUMBERS][4];
    char merged_text[8];       // the one label when the two would overlap: "H:MM"
    AnalogPart shape[ANALOG_SHAPE_PARTS];
    AnalogPart seconds[ANALOG_SECONDS_PARTS];
};

inline AnalogFace analog_face(int hour, int minute, int second = 0)
{
    AnalogFace f = {};
    minute %= 60;
    second = ((second % 60) + 60) % 60;
    float th = analog_hour_turn(hour, minute);
    float tm = analog_minute_turn(minute);
    float ts = second / 60.0f;
    f.shape[0] = analog_straight_hand(tm, analog_minute_hand_len(tm), MINUTE_HAND_W, 0.0f);
    f.shape[1] = analog_straight_hand(th, HOUR_HAND_LEN, HOUR_HAND_W, 0.0f);
    f.shape[2] = analog_disc_part({ANALOG_CX, ANALOG_CY}, HUB_R);
    f.seconds[0] = analog_straight_hand(ts, SECOND_HAND_LEN, SECOND_HAND_W, SECOND_HAND_TAIL);
    f.seconds[1] = analog_disc_part({ANALOG_CX, ANALOG_CY}, SECOND_CAP_R);
    f.minute_end = f.shape[0].pt[1];
    f.hour_end = f.shape[1].pt[1];
    f.second_end = f.seconds[0].pt[1];
    f.hour_place = ((hour % 12 + 12) % 12) * (RING_PLACES / MARK_COUNT);
    f.minute_place = minute;
    f.number_want[0] = ring_place_point(f.hour_place);
    f.number_want[1] = ring_place_point(minute);
    snprintf(f.number_text[0], sizeof(f.number_text[0]), "%d", analog_hour_number(hour));
    snprintf(f.number_text[1], sizeof(f.number_text[1]), "%d", minute);
    snprintf(f.merged_text, sizeof(f.merged_text), "%d:%02d", analog_hour_number(hour), minute);
    return f;
}

// Place i shows its tick or dot: every place but the hour's and the minute's.
inline bool analog_shows_mark(const AnalogFace &f, int i)
{
    return (i != f.minute_place) && (i != f.hour_place);
}

/* ---------- the pictures' boxes ---------- */

// A picture's box on the screen, whole pixels.
struct AnalogBox {
    int x;
    int y;
    int w;
    int h;
};

// Room for the anti aliased edge.
constexpr int ANALOG_EDGE_PX = 2;

struct AnalogBounds {
    float x0, y0, x1, y1;
    void add(AnalogPoint c, float r)
    {
        x0 = fminf(x0, c.x - r);
        y0 = fminf(y0, c.y - r);
        x1 = fmaxf(x1, c.x + r);
        y1 = fmaxf(y1, c.y + r);
    }
    void add(const AnalogBounds &b)
    {
        x0 = fminf(x0, b.x0);
        y0 = fminf(y0, b.y0);
        x1 = fmaxf(x1, b.x1);
        y1 = fmaxf(y1, b.y1);
    }
};

constexpr AnalogBounds ANALOG_NO_BOUNDS = {1e9f, 1e9f, -1e9f, -1e9f};

// The box that holds the shape and its shadow, kept on the screen.
inline AnalogBox analog_box_of(const AnalogBounds &b)
{
    int x0 = (int)floorf(b.x0) - ANALOG_EDGE_PX;
    int y0 = (int)floorf(b.y0) - ANALOG_EDGE_PX;
    int x1 = (int)ceilf(b.x1) + ANALOG_EDGE_PX + SHADOW_DX;
    int y1 = (int)ceilf(b.y1) + ANALOG_EDGE_PX + SHADOW_DY;
    x0 = (x0 < 0) ? 0 : x0;
    y0 = (y0 < 0) ? 0 : y0;
    x1 = (x1 > TEXT_SCREEN) ? TEXT_SCREEN : x1;
    y1 = (y1 > TEXT_SCREEN) ? TEXT_SCREEN : y1;
    return {x0, y0, x1 - x0, y1 - y0};
}

inline bool analog_boxes_touch(const AnalogBox &a, const AnalogBox &b)
{
    return (a.x < b.x + b.w) && (b.x < a.x + a.w) && (a.y < b.y + b.h) && (b.y < a.y + a.h);
}

// The ink's bounds of one part (a line's and a disc's round edge).
inline void analog_part_bounds(const AnalogPart &p, AnalogBounds *b)
{
    switch (p.kind) {
    case AnalogPartKind::LINE:
        b->add(p.pt[0], p.size / 2.0f);
        b->add(p.pt[1], p.size / 2.0f);
        break;
    case AnalogPartKind::DISC:
        b->add(p.pt[0], p.size);
        break;
    }
}

inline AnalogBounds analog_parts_bounds(const AnalogPart *parts, int n)
{
    AnalogBounds b = ANALOG_NO_BOUNDS;
    for (int i = 0; i < n; i++) {
        analog_part_bounds(parts[i], &b);
    }
    return b;
}

// The clock shape for this time: the hour and minute hands and the hub.
inline AnalogBox analog_shape_box(const AnalogFace &f)
{
    return analog_box_of(analog_parts_bounds(f.shape, ANALOG_SHAPE_PARTS));
}

// Bytes of a picture with 2 color bytes and 1 alpha byte per pixel (LVGL's RGB565A8).
inline size_t analog_picture_bytes(const AnalogBox &b)
{
    return (size_t)b.w * b.h * 3;
}

// The largest clock shape box over the 12 hours, in pixels and in rows, so a buffer reserved once holds every
// minute's.
inline size_t analog_shape_max_pixels(void)
{
    size_t most = 0;
    for (int t = 0; t < 12 * 60; t++) {
        AnalogBox b = analog_shape_box(analog_face(t / 60, t % 60));
        size_t px = (size_t)b.w * b.h;
        most = (px > most) ? px : most;
    }
    return most;
}

inline int analog_shape_max_h(void)
{
    int most = 0;
    for (int t = 0; t < 12 * 60; t++) {
        AnalogBox b = analog_shape_box(analog_face(t / 60, t % 60));
        most = (b.h > most) ? b.h : most;
    }
    return most;
}

/* ---------- the numbers' glyphs ---------- */

// One glyph of a 4 bit per pixel LVGL bitmap font (lv_font_fmt_txt, plain bitmaps, rows packed without
// padding, high nibble first, as tools/make_font.py writes them). Each app looks them up in its fonts.
struct AnalogGlyph {
    int adv_16 = 0;  // advance in 1/16 px
    int box_w = 0;
    int box_h = 0;
    int ofs_x = 0;
    int ofs_y = 0;   // bottom of the box above the baseline
    const uint8_t *bits = nullptr;
};

using AnalogGlyphLookup = bool (*)(TextFont font, char c, AnalogGlyph *out);

inline int analog_nibble(const AnalogGlyph &g, int row, int col)
{
    size_t i = (size_t)row * g.box_w + col;
    return (g.bits[i / 2] >> ((i & 1) ? 0 : 4)) & 0x0F;
}

// Calls fn(x, y, nibble) for each inked pixel of text, x from the text's start and y from its baseline (down),
// on whole pixels as LVGL draws a label.
template <class Fn>
void analog_text_pixels(TextFont font, const char *text, AnalogGlyphLookup lookup, Fn fn)
{
    if (lookup == nullptr) {
        return;
    }
    int adv_16 = 0;
    for (const char *p = text; *p != '\0'; p++) {
        AnalogGlyph g;
        if (!lookup(font, *p, &g)) {
            continue;
        }
        int gx = (adv_16 + 8) / 16 + g.ofs_x;
        int gy = -g.ofs_y - g.box_h;
        for (int row = 0; row < g.box_h; row++) {
            for (int col = 0; col < g.box_w; col++) {
                int nib = analog_nibble(g, row, col);
                if (nib != 0) {
                    fn(gx + col, gy + row, nib);
                }
            }
        }
        adv_16 += g.adv_16;
    }
}

// Where text centered on c by its ink draws: its start and baseline, and its ink's bounds on the screen.
struct AnalogTextPlace {
    bool ink;
    int left;
    int baseline;
    AnalogBounds bounds;
};

inline AnalogTextPlace analog_text_place(AnalogPoint c, TextFont font, const char *text, AnalogGlyphLookup lookup)
{
    int x0 = 1 << 20, y0 = 1 << 20, x1 = -(1 << 20), y1 = -(1 << 20);
    analog_text_pixels(font, text, lookup, [&](int x, int y, int) {
        x0 = (x < x0) ? x : x0;
        y0 = (y < y0) ? y : y0;
        x1 = (x + 1 > x1) ? x + 1 : x1;
        y1 = (y + 1 > y1) ? y + 1 : y1;
    });
    AnalogTextPlace t = {};
    if (x1 <= x0) {
        t.bounds = {c.x, c.y, c.x, c.y};
        return t;
    }
    t.ink = true;
    t.left = (int)lroundf(c.x - (x0 + x1) / 2.0f);
    t.baseline = (int)lroundf(c.y - (y0 + y1) / 2.0f);
    t.bounds = {(float)(t.left + x0), (float)(t.baseline + y0), (float)(t.left + x1), (float)(t.baseline + y1)};
    return t;
}

/* ---------- drawing ---------- */

// Coverage 0..255 of one picture: cov[row * w + col] for the box's pixels.
struct AnalogCanvas {
    AnalogBox box;
    uint8_t *cov;

    // Adds v (0..1) at screen pixel (x, y), keeping the larger value: the parts make one shape.
    void add(int x, int y, float v)
    {
        if ((x < box.x) || (y < box.y) || (x >= box.x + box.w) || (y >= box.y + box.h) || (v <= 0.0f)) {
            return;
        }
        int c = (int)(analog_clamp01(v) * 255.0f + 0.5f);
        uint8_t &d = cov[(size_t)(y - box.y) * box.w + (x - box.x)];
        if (c > d) {
            d = (uint8_t)c;
        }
    }

    // The screen pixels within r of c, clipped to the box: calls fn(x, y, pixel center).
    template <class Fn>
    void around(AnalogPoint c, float r, Fn fn)
    {
        int x0 = (int)floorf(c.x - r - 1.0f);
        int y0 = (int)floorf(c.y - r - 1.0f);
        int x1 = (int)ceilf(c.x + r + 1.0f);
        int y1 = (int)ceilf(c.y + r + 1.0f);
        x0 = (x0 < box.x) ? box.x : x0;
        y0 = (y0 < box.y) ? box.y : y0;
        x1 = (x1 > box.x + box.w) ? box.x + box.w : x1;
        y1 = (y1 > box.y + box.h) ? box.y + box.h : y1;
        for (int y = y0; y < y1; y++) {
            for (int x = x0; x < x1; x++) {
                fn(x, y, AnalogPoint{x + 0.5f, y + 0.5f});
            }
        }
    }
};

inline float analog_disc_cover(AnalogPoint p, AnalogPoint c, float r)
{
    return analog_clamp01(r + 0.5f - analog_dist(p, c));
}

// A straight line from a to b, w wide, with round ends: half circles centered on a and b.
inline float analog_line_cover(AnalogPoint p, AnalogPoint a, AnalogPoint b, float w)
{
    float dx = b.x - a.x;
    float dy = b.y - a.y;
    float len2 = dx * dx + dy * dy;
    float t = (len2 > 0.0f) ? analog_clamp01(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2) : 0.0f;
    AnalogPoint q = {a.x + dx * t, a.y + dy * t};
    return analog_clamp01(w / 2.0f + 0.5f - analog_dist(p, q));
}

inline void analog_line(AnalogCanvas &cv, AnalogPoint a, AnalogPoint b, float w)
{
    AnalogPoint mid = {(a.x + b.x) / 2.0f, (a.y + b.y) / 2.0f};
    float reach = analog_dist(a, b) / 2.0f + w;
    cv.around(mid, reach, [&](int x, int y, AnalogPoint p) {
        cv.add(x, y, analog_line_cover(p, a, b, w));
    });
}

inline void analog_dot(AnalogCanvas &cv, AnalogPoint c, float r)
{
    cv.around(c, r, [&](int x, int y, AnalogPoint p) {
        cv.add(x, y, analog_disc_cover(p, c, r));
    });
}

// Draws text centered on c by its ink.
inline void analog_number(AnalogCanvas &cv, AnalogPoint c, TextFont font, const char *text, AnalogGlyphLookup lookup)
{
    AnalogTextPlace t = analog_text_place(c, font, text, lookup);
    if (!t.ink) {
        return;
    }
    analog_text_pixels(font, text, lookup, [&](int x, int y, int nib) {
        cv.add(t.left + x, t.baseline + y, nib / 15.0f);
    });
}

inline float analog_part_cover(const AnalogPart &part, AnalogPoint p)
{
    switch (part.kind) {
    case AnalogPartKind::LINE:
        return analog_line_cover(p, part.pt[0], part.pt[1], part.size);
    case AnalogPartKind::DISC:
        return analog_disc_cover(p, part.pt[0], part.size);
    }
    return 0.0f;
}

// The coverage 0..255 the canvas keeps for v (0..1).
inline int analog_cover_byte(float v)
{
    return (v <= 0.0f) ? 0 : (int)(analog_clamp01(v) * 255.0f + 0.5f);
}

// The parts' coverage at the pixel centered on p, 0..255, the larger of each part's (as the canvas keeps it).
inline int analog_parts_cover(const AnalogPart *parts, int n, AnalogPoint p)
{
    int most = 0;
    for (int i = 0; i < n; i++) {
        AnalogBounds b = ANALOG_NO_BOUNDS;
        analog_part_bounds(parts[i], &b);
        if ((p.x < b.x0 - 1.0f) || (p.x > b.x1 + 1.0f) || (p.y < b.y0 - 1.0f) || (p.y > b.y1 + 1.0f)) {
            continue;
        }
        int c = analog_cover_byte(analog_part_cover(parts[i], p));
        most = (c > most) ? c : most;
    }
    return most;
}

inline void analog_part(AnalogCanvas &cv, const AnalogPart &part)
{
    AnalogBounds b = ANALOG_NO_BOUNDS;
    analog_part_bounds(part, &b);
    AnalogPoint mid = {(b.x0 + b.x1) / 2.0f, (b.y0 + b.y1) / 2.0f};
    float reach = fmaxf(b.x1 - b.x0, b.y1 - b.y0) / 2.0f + 1.0f;
    cv.around(mid, reach, [&](int x, int y, AnalogPoint p) {
        cv.add(x, y, analog_part_cover(part, p));
    });
}

// The white clock shape's coverage in box (cov: box.w * box.h bytes): the hour and minute hands and the hub, as
// one shape.
inline void analog_shape_coverage(const AnalogFace &f, AnalogBox box, uint8_t *cov)
{
    memset(cov, 0, (size_t)box.w * box.h);
    AnalogCanvas cv = {box, cov};
    for (const AnalogPart &part : f.shape) {
        analog_part(cv, part);
    }
}

/* ---------- the seconds ---------- */

// The seconds hand and its cap as a few small pictures: bands of SECONDS_BAND_H rows, each as narrow as the ink
// and the shadow in its rows, so a slanted hand costs a strip, not its whole box.
constexpr int SECONDS_BAND_H = 12;
constexpr int SECONDS_BANDS_MAX = TEXT_SCREEN / SECONDS_BAND_H + 2;

struct AnalogSeconds {
    int count;
    AnalogBox band[SECONDS_BANDS_MAX];
};

// The columns [x0, x1) the parts' ink (with the anti aliased edge) may reach in the rows [y0, y1); x0 >= x1 when
// none.
inline void analog_parts_columns(const AnalogPart *parts, int n, float y0, float y1, float *x0, float *x1)
{
    *x0 = 1e9f;
    *x1 = -1e9f;
    const float m = ANALOG_EDGE_PX;
    for (int i = 0; i < n; i++) {
        const AnalogPart &p = parts[i];
        float lo = 1e9f, hi = -1e9f;
        if (p.kind == AnalogPartKind::LINE) {
            // The line's middle within r of the rows: the stretch of t where its y is in [y0 - r, y1 + r].
            float r = p.size / 2.0f + m;
            AnalogPoint a = p.pt[0], b = p.pt[1];
            float t0 = 0.0f, t1 = 1.0f;
            float dy = b.y - a.y;
            if (fabsf(dy) < 1e-6f) {
                if ((a.y < y0 - r) || (a.y > y1 + r)) {
                    continue;
                }
            } else {
                float ta = (y0 - r - a.y) / dy;
                float tb = (y1 + r - a.y) / dy;
                t0 = fmaxf(t0, fminf(ta, tb));
                t1 = fminf(t1, fmaxf(ta, tb));
                if (t0 > t1) {
                    continue;
                }
            }
            float xa = a.x + (b.x - a.x) * t0;
            float xb = a.x + (b.x - a.x) * t1;
            lo = fminf(xa, xb) - r;
            hi = fmaxf(xa, xb) + r;
        } else {  // a disc
            AnalogBounds b = ANALOG_NO_BOUNDS;
            analog_part_bounds(p, &b);
            if ((b.y1 + m < y0) || (b.y0 - m > y1)) {
                continue;
            }
            lo = b.x0 - m;
            hi = b.x1 + m;
        }
        *x0 = fminf(*x0, lo);
        *x1 = fmaxf(*x1, hi);
    }
}

// The seconds' bands for this face: their ink and their shadow (SHADOW_DX right, SHADOW_DY down), kept on the
// screen. The bands only depend on the second.
inline void analog_seconds_bands(const AnalogFace &f, AnalogSeconds *s)
{
    s->count = 0;
    AnalogBounds all = analog_parts_bounds(f.seconds, ANALOG_SECONDS_PARTS);
    AnalogBox box = analog_box_of(all);
    for (int y = box.y; (y < box.y + box.h) && (s->count < SECONDS_BANDS_MAX); y += SECONDS_BAND_H) {
        int y1 = (y + SECONDS_BAND_H < box.y + box.h) ? y + SECONDS_BAND_H : box.y + box.h;
        float ax0, ax1, bx0, bx1;
        analog_parts_columns(f.seconds, ANALOG_SECONDS_PARTS, (float)y, (float)y1, &ax0, &ax1);
        analog_parts_columns(f.seconds, ANALOG_SECONDS_PARTS, (float)(y - SHADOW_DY), (float)(y1 - SHADOW_DY), &bx0,
                             &bx1);
        float x0 = fminf(ax0, bx0 + SHADOW_DX);
        float x1 = fmaxf(ax1, bx1 + SHADOW_DX);
        int c0 = (int)floorf(x0);
        int c1 = (int)ceilf(x1);
        c0 = (c0 < 0) ? 0 : c0;
        c1 = (c1 > TEXT_SCREEN) ? TEXT_SCREEN : c1;
        if (c0 >= c1) {
            continue;
        }
        s->band[s->count++] = {c0, y, c1 - c0, y1 - y};
    }
}

// The seconds' pixels in box b (one of its bands), drawn over the shape's finished picture: put(col, row, gray,
// alpha) with gray and alpha 0..255 (straight alpha). They are worked out so that the shape's picture with these
// over it shows what one picture of the shape and the seconds together would: white where either is, and one
// shadow, the larger of the two shapes' shadows, never on white. Over the shape's white they add nothing.
template <class Put>
void analog_seconds_pixels(const AnalogFace &f, const AnalogBox &b, Put put)
{
    const float opa = OPA_SHADOW / 255.0f;
    for (int row = 0; row < b.h; row++) {
        for (int col = 0; col < b.w; col++) {
            AnalogPoint p = {b.x + col + 0.5f, b.y + row + 0.5f};
            AnalogPoint q = {p.x - SHADOW_DX, p.y - SHADOW_DY};
            int sec = analog_parts_cover(f.seconds, ANALOG_SECONDS_PARTS, p);
            int sec_q = analog_parts_cover(f.seconds, ANALOG_SECONDS_PARTS, q);
            if ((sec == 0) && (sec_q == 0)) {
                put(col, row, 0, 0);
                continue;
            }
            float ca = analog_parts_cover(f.shape, ANALOG_SHAPE_PARTS, p) / 255.0f;
            float sa = analog_parts_cover(f.shape, ANALOG_SHAPE_PARTS, q) / 255.0f * opa;
            float u = fmaxf(ca, sec / 255.0f);
            float sh = fmaxf(sa, sec_q / 255.0f * opa);
            // Under the shape's picture the video keeps (1 - ca)(1 - sa); together it keeps (1 - u)(1 - sh).
            float under = (1.0f - ca) * (1.0f - sa);
            float a = (under > 0.0f) ? analog_clamp01(1.0f - (1.0f - u) * (1.0f - sh) / under) : 0.0f;
            // The white: u = a * gray + (1 - a) * ca.
            float gray = (a > 0.0f) ? analog_clamp01((u - (1.0f - a) * ca) / a) : 0.0f;
            put(col, row, (int)(gray * 255.0f + 0.5f), (int)(a * 255.0f + 0.5f));
        }
    }
}

// The seconds' band b in planes as analog_finish_planes writes them: colors (native RGB565) and alphas 0..alpha_max.
inline void analog_seconds_planes(const AnalogFace &f, const AnalogBox &b, uint16_t *color, uint8_t *alpha,
                                  int alpha_max)
{
    analog_seconds_pixels(f, b, [&](int col, int row, int gray, int a) {
        size_t i = (size_t)row * b.w + col;
        color[i] = analog_gray565(gray);
        alpha[i] = (uint8_t)((a * alpha_max + 127) / 255);
    });
}

// The most bytes the seconds take over the 60 seconds: header bytes per band plus bytes(box) for each, every part
// rounded up to 8 bytes, so a block reserved once holds every second's.
template <class Bytes>
size_t analog_seconds_max_bytes(size_t header, Bytes bytes)
{
    size_t most = 0;
    AnalogSeconds s;
    for (int sec = 0; sec < 60; sec++) {
        analog_seconds_bands(analog_face(0, 0, sec), &s);
        size_t total = ((size_t)s.count * header + 7) & ~(size_t)7;
        for (int i = 0; i < s.count; i++) {
            total += (bytes(s.band[i]) + 7) & ~(size_t)7;
        }
        most = (total > most) ? total : most;
    }
    return most;
}

/* ---------- the marks as pictures ---------- */

// The ticks, the divisions and the numbers are small pictures, not strips round the edge: a picture per tick or
// dot, and one per number with every tick, dot or other number whose box it touches (so close parts share one
// shadow and no part shadows another). No two pictures' boxes overlap. At most RING_PLACES + 1 pictures.
constexpr int ANALOG_PICTURES_MAX = RING_PLACES + 1;

struct AnalogPicture {
    AnalogBox box;
    uint64_t marks;   // bit i: the tick or dot at place i
    uint8_t numbers;  // bit n: number n (0 the hour, 1 the minute)
};

struct AnalogMarks {
    AnalogPoint number_at[ANALOG_NUMBERS];  // each number's center, fitted inside the safe square
    int numbers;                            // 2, or 1 when they merged: number 0 is then the "H:MM" label
    uint8_t mark_opa[RING_PLACES];          // each tick's or dot's opacity, 0..255: lower near a number
    int count;
    AnalogPicture pic[ANALOG_PICTURES_MAX];
};

// Number n's text: the hour or the minute, or the merged label.
inline const char *analog_number_text(const AnalogFace &f, const AnalogMarks &m, int n)
{
    return (m.numbers == 1) ? f.merged_text : f.number_text[n];
}

// Whether two inks overlap (touching edges do not).
inline bool analog_ink_overlap(const AnalogBounds &a, const AnalogBounds &b)
{
    return (a.x0 < b.x1) && (b.x0 < a.x1) && (a.y0 < b.y1) && (b.y0 < a.y1);
}

inline AnalogBounds analog_mark_bounds(int i)
{
    AnalogBounds b = ANALOG_NO_BOUNDS;
    if (ring_place_is_mark(i)) {
        AnalogTick t = ring_tick(i);
        b.add(t.a, TICK_W / 2.0f);
        b.add(t.b, TICK_W / 2.0f);
    } else {
        b.add(ring_place_point(i), DIVISION_DOT_R);
    }
    return b;
}

inline bool analog_bounds_in_safe(const AnalogBounds &b)
{
    return analog_in_safe({b.x0, b.y0}) && analog_in_safe({b.x1, b.y0}) && analog_in_safe({b.x0, b.y1}) &&
           analog_in_safe({b.x1, b.y1});
}

// The distance from the segment a to b to the box b (0 when they touch).
inline float analog_segment_box_dist(AnalogPoint a, AnalogPoint b, const AnalogBounds &box)
{
    auto point_box = [&](AnalogPoint p) {
        float dx = fmaxf(fmaxf(box.x0 - p.x, p.x - box.x1), 0.0f);
        float dy = fmaxf(fmaxf(box.y0 - p.y, p.y - box.y1), 0.0f);
        return hypotf(dx, dy);
    };
    auto point_segment = [&](AnalogPoint p) {
        float dx = b.x - a.x, dy = b.y - a.y;
        float len2 = dx * dx + dy * dy;
        float t = (len2 > 0.0f) ? analog_clamp01(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2) : 0.0f;
        return hypotf(p.x - (a.x + dx * t), p.y - (a.y + dy * t));
    };
    // The segment crosses the box when a point of it is inside: sample its ends and, against each of the box's
    // sides, where it meets that side's line.
    float best = fminf(point_box(a), point_box(b));
    const float xs[] = {box.x0, box.x1};
    const float ys[] = {box.y0, box.y1};
    for (float x : xs) {
        if (fabsf(b.x - a.x) > 1e-6f) {
            float t = (x - a.x) / (b.x - a.x);
            if ((t >= 0.0f) && (t <= 1.0f)) {
                best = fminf(best, point_box({x, a.y + (b.y - a.y) * t}));
            }
        }
    }
    for (float y : ys) {
        if (fabsf(b.y - a.y) > 1e-6f) {
            float t = (y - a.y) / (b.y - a.y);
            if ((t >= 0.0f) && (t <= 1.0f)) {
                best = fminf(best, point_box({a.x + (b.x - a.x) * t, y}));
            }
        }
    }
    AnalogPoint corners[] = {{box.x0, box.y0}, {box.x1, box.y0}, {box.x0, box.y1}, {box.x1, box.y1}};
    for (AnalogPoint c : corners) {
        best = fminf(best, point_segment(c));
    }
    return best;
}

// How far place i's tick or dot (its ink) is from the box b.
inline float analog_mark_box_dist(int i, const AnalogBounds &b)
{
    if (ring_place_is_mark(i)) {
        AnalogTick t = ring_tick(i);
        return analog_segment_box_dist(t.a, t.b, b) - TICK_W / 2.0f;
    }
    AnalogPoint p = ring_place_point(i);
    return analog_segment_box_dist(p, p, b) - DIVISION_DOT_R;
}

// A mark's opacity (0..1) at distance d from the nearest number's ink.
inline float analog_mark_fade(float d)
{
    float u = analog_clamp01((d - MARK_FADE_NEAR) / (MARK_FADE_FAR - MARK_FADE_NEAR));
    return MARK_FADE_OPA + (1.0f - MARK_FADE_OPA) * u * u * (3.0f - 2.0f * u);
}

// Where text centered at want draws, moved toward the center in steps of 1/200 of the way until its ink is inside
// the safe square (the center itself if nothing nearer fits).
inline AnalogPoint analog_fit_number(AnalogPoint want, const char *text, AnalogGlyphLookup lookup)
{
    for (int step = 0; step <= 200; step++) {
        float u = step / 200.0f;
        AnalogPoint c = {want.x + (ANALOG_CX - want.x) * u, want.y + (ANALOG_CY - want.y) * u};
        if (analog_bounds_in_safe(analog_text_place(c, ANALOG_NUMBER_FONT, text, lookup).bounds)) {
            return c;
        }
    }
    return {ANALOG_CX, ANALOG_CY};
}

// Fills m with the marks' pictures for this face (m is about 2 KB, so the caller keeps it off the stack: Aerials
// in its snapshot buffer, Album Clock in a lent slot).
inline void analog_marks(const AnalogFace &f, AnalogGlyphLookup lookup, AnalogMarks *m)
{
    m->count = 0;
    uint64_t left = 0;  // the ticks and dots not in a picture yet
    for (int i = 0; i < RING_PLACES; i++) {
        if (analog_shows_mark(f, i)) {
            left |= (uint64_t)1 << i;
        }
    }
    // Each number fitted in on its place; when their inks overlap, the merged label at the middle of the two.
    AnalogBounds bounds[ANALOG_NUMBERS];
    for (int n = 0; n < ANALOG_NUMBERS; n++) {
        m->number_at[n] = analog_fit_number(f.number_want[n], f.number_text[n], lookup);
        bounds[n] = analog_text_place(m->number_at[n], ANALOG_NUMBER_FONT, f.number_text[n], lookup).bounds;
    }
    m->numbers = ANALOG_NUMBERS;
    if (analog_ink_overlap(bounds[0], bounds[1])) {
        AnalogPoint mid = {(m->number_at[0].x + m->number_at[1].x) / 2.0f, (m->number_at[0].y + m->number_at[1].y) / 2.0f};
        m->numbers = 1;
        m->number_at[0] = analog_fit_number(mid, f.merged_text, lookup);
        m->number_at[1] = m->number_at[0];
        bounds[0] = analog_text_place(m->number_at[0], ANALOG_NUMBER_FONT, f.merged_text, lookup).bounds;
    }
    // Each tick's or dot's opacity from its distance to the nearest number's ink.
    for (int i = 0; i < RING_PLACES; i++) {
        float d = 1e9f;
        for (int n = 0; n < m->numbers; n++) {
            d = fminf(d, analog_mark_box_dist(i, bounds[n]));
        }
        m->mark_opa[i] = (uint8_t)(analog_mark_fade(d) * 255.0f + 0.5f);
    }
    // A picture per number, then the ticks and dots each one touches, then the two numbers together when they
    // touch; again until nothing changes, since a grown picture may touch more.
    for (int n = 0; n < m->numbers; n++) {
        m->pic[n] = {analog_box_of(bounds[n]), 0, (uint8_t)(1 << n)};
    }
    m->count = m->numbers;
    bool changed = true;
    while (changed) {
        changed = false;
        for (int p = 0; p < m->count; p++) {
            for (int i = 0; i < RING_PLACES; i++) {
                if (((left >> i) & 1) == 0) {
                    continue;
                }
                AnalogBounds d = analog_mark_bounds(i);
                if (analog_boxes_touch(analog_box_of(d), m->pic[p].box)) {
                    bounds[p].add(d);
                    m->pic[p].box = analog_box_of(bounds[p]);
                    m->pic[p].marks |= (uint64_t)1 << i;
                    left &= ~((uint64_t)1 << i);
                    changed = true;
                }
            }
        }
        if ((m->numbers == 2) && (m->count >= 2) && (m->pic[1].numbers != 0) &&
                analog_boxes_touch(m->pic[0].box, m->pic[1].box)) {
            bounds[0].add(bounds[1]);
            m->pic[0].box = analog_box_of(bounds[0]);
            m->pic[0].marks |= m->pic[1].marks;
            m->pic[0].numbers |= m->pic[1].numbers;
            m->count = 1;
            changed = true;
        }
    }
    for (int i = 0; i < RING_PLACES; i++) {
        if ((left >> i) & 1) {
            m->pic[m->count++] = {analog_box_of(analog_mark_bounds(i)), (uint64_t)1 << i, 0};
        }
    }
}

// Picture p's coverage (cov: its box's pixels). A faded tick or dot is drawn at its opacity, so its white and
// its shadow (analog_finish) fade together.
inline void analog_mark_coverage(const AnalogFace &f, const AnalogMarks &m, const AnalogPicture &p, uint8_t *cov,
                                 AnalogGlyphLookup lookup)
{
    memset(cov, 0, (size_t)p.box.w * p.box.h);
    AnalogCanvas cv = {p.box, cov};
    for (int i = 0; i < RING_PLACES; i++) {
        if (((p.marks >> i) & 1) == 0) {
            continue;
        }
        float opa = m.mark_opa[i] / 255.0f;
        AnalogPoint c = ring_place_point(i);
        bool tick = ring_place_is_mark(i);
        AnalogTick t = tick ? ring_tick(i) : AnalogTick{c, c};
        float r = tick ? TICK_LEN / 2.0f + TICK_W : DIVISION_DOT_R;
        cv.around(c, r, [&](int x, int y, AnalogPoint q) {
            float v = tick ? analog_line_cover(q, t.a, t.b, TICK_W) : analog_disc_cover(q, c, DIVISION_DOT_R);
            cv.add(x, y, v * opa);
        });
    }
    for (int n = 0; n < m.numbers; n++) {
        if ((p.numbers >> n) & 1) {
            analog_number(cv, m.number_at[n], ANALOG_NUMBER_FONT, analog_number_text(f, m, n), lookup);
        }
    }
}

// The most bytes the marks take over the 12 hours: header bytes per picture plus bytes(box) for each, every
// part rounded up to 8 bytes, so a block reserved once holds every minute's. work: room for one AnalogMarks.
template <class Bytes>
size_t analog_marks_max_bytes(AnalogGlyphLookup lookup, size_t header, Bytes bytes, AnalogMarks *work)
{
    size_t most = 0;
    for (int t = 0; t < 12 * 60; t++) {
        AnalogFace f = analog_face(t / 60, t % 60);
        analog_marks(f, lookup, work);
        size_t total = ((size_t)work->count * header + 7) & ~(size_t)7;
        for (int p = 0; p < work->count; p++) {
            total += (bytes(work->pic[p].box) + 7) & ~(size_t)7;
        }
        most = (total > most) ? total : most;
    }
    return most;
}

/* ---------- the shadow ---------- */

// Turns a coverage picture into the final one: the shape in white over its black shadow (the same coverage
// SHADOW_DX right and SHADOW_DY down at OPA_SHADOW), so no part shadows another. Calls put(col, row, gray,
// alpha) for every pixel, gray and alpha 0..255 (straight alpha), from the last pixel to the first; the shadow
// comes from pixels before the one being put, so put may write over cov at (col, row).
template <class Put>
void analog_finish(const uint8_t *cov, int w, int h, Put put)
{
    const float shadow_opa = OPA_SHADOW / 255.0f;
    for (int row = h - 1; row >= 0; row--) {
        for (int col = w - 1; col >= 0; col--) {
            float white = cov[(size_t)row * w + col] / 255.0f;
            float shadow = 0.0f;
            if ((col >= SHADOW_DX) && (row >= SHADOW_DY)) {
                shadow = cov[(size_t)(row - SHADOW_DY) * w + (col - SHADOW_DX)] / 255.0f * shadow_opa;
            }
            float a = white + shadow * (1.0f - white);
            int gray = (a > 0.0f) ? (int)(255.0f * white / a + 0.5f) : 0;
            put(col, row, gray, (int)(a * 255.0f + 0.5f));
        }
    }
}

// A picture with its colors (native RGB565) and alphas (0..alpha_max) in separate planes, alpha last: the
// player's overlay format (with spans after it) and LVGL's RGB565A8. The alpha plane holds the coverage
// first, so the picture needs no buffer beyond its own.
inline void analog_finish_planes(int w, int h, uint16_t *color, uint8_t *alpha, int alpha_max)
{
    analog_finish(alpha, w, h, [&](int col, int row, int gray, int a) {
        size_t i = (size_t)row * w + col;
        color[i] = analog_gray565(gray);
        alpha[i] = (uint8_t)((a * alpha_max + 127) / 255);
    });
}

// The overlay's spans: per row the first and one past the last column with any alpha.
inline void analog_spans(const uint8_t *alpha, int w, int h, uint16_t *span)
{
    for (int row = 0; row < h; row++) {
        const uint8_t *a = alpha + (size_t)row * w;
        int first = w;
        int end = 0;
        for (int col = 0; col < w; col++) {
            if (a[col] != 0) {
                first = (col < first) ? col : first;
                end = col + 1;
            }
        }
        span[2 * row] = (uint16_t)((first < end) ? first : 0);
        span[2 * row + 1] = (uint16_t)end;
    }
}

} // namespace esp_brookesia::apps::aerials
