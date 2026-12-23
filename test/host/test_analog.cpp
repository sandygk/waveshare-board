// The analog clock of Aerials Clock and Album Clock (aerials_analog.hpp): the 60 places on the rounded square,
// the 12 ticks and 48 division dots, the hour moving on with the minutes, the plain round ended hour and minute
// hands, the straight seconds hand with its tail and cap, the hub on top, the minute hand's cap short of the ring, the minute
// number in place of its tick or dot and the hour number in place of its mark's tick, one "H:MM" label when the
// two would overlap, the numbers kept inside the safe rounded square, the marks faded near the numbers, one shadow
// for all the hands (the seconds' bands drawn over the hands look as one picture) and one for the marks, the
// pictures' boxes and memory, Aerials' overlay groups, and the middle key's mode order with the analog step in
// both apps. The renders are in test_photos (photos_analog_*.png).
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "lvgl.h"
#include "aerials_analog.hpp"
#include "aerials_analog_slots.hpp"
#include "aerials_keys.hpp"
#include "aerials_layout.hpp"
#include "aerials_seconds.hpp"
#include "overlay_blend.hpp"
#include "photos_analog.hpp"
#include "photos_layout.hpp"

using namespace esp_brookesia::apps::aerials;
namespace video = esp_brookesia::apps::video;

extern "C" const lv_font_t aerials_font_analog_39;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static bool near(float a, float b, float tol)
{
    return fabsf(a - b) <= tol;
}

static std::string read_file(const char *path)
{
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// The apps' lookup (aerials_analog_glyphs.hpp) over the same generated font file.
static bool lookup(TextFont font, char c, AnalogGlyph *out)
{
    if (font != ANALOG_NUMBER_FONT) {
        return false;
    }
    const lv_font_fmt_txt_dsc_t *fd = (const lv_font_fmt_txt_dsc_t *)aerials_font_analog_39.dsc;
    unsigned cp = (unsigned char)c;
    for (int i = 0; i < fd->cmap_num; i++) {
        const lv_font_fmt_txt_cmap_t &cm = fd->cmaps[i];
        if (cp >= cm.range_start && cp < cm.range_start + cm.range_length) {
            const lv_font_fmt_txt_glyph_dsc_t &gd = fd->glyph_dsc[cm.glyph_id_start + (cp - cm.range_start)];
            out->adv_16 = (int)gd.adv_w;
            out->box_w = gd.box_w;
            out->box_h = gd.box_h;
            out->ofs_x = gd.ofs_x;
            out->ofs_y = gd.ofs_y;
            out->bits = fd->glyph_bitmap + gd.bitmap_index;
            return true;
        }
    }
    return false;
}

// The mockup's numbers at 320 px, times 1.5: if a size changes in the header, this says so.
static void test_sizes()
{
    CHECK(ANALOG_SCALE == 1.5f, "scale %g", ANALOG_SCALE);
    CHECK(near(MARK_INSET, 34.5f, 1e-4f) && near(MARK_CORNER_R, 84.0f, 1e-4f), "ring inset %g radius %g", MARK_INSET,
          MARK_CORNER_R);
    CHECK(near(TICK_LEN, 21.0f, 1e-4f) && near(TICK_W, 3.3f, 1e-4f), "ticks %g long, %g wide", TICK_LEN, TICK_W);
    CHECK(near(DIVISION_DOT_R, 1.8f, 1e-4f), "division dots %g", DIVISION_DOT_R);
    CHECK(near(HOUR_HAND_W, 7.5f, 1e-4f) && near(HOUR_HAND_LEN, 142.5f, 1e-4f), "hour hand %g wide, %g long",
          HOUR_HAND_W, HOUR_HAND_LEN);
    CHECK(near(MINUTE_HAND_W, 5.625f, 1e-4f) && near(MINUTE_HAND_LEN, 180.0f, 1e-4f) && near(MINUTE_HAND_GAP, 18.0f, 1e-4f),
          "minute hand %g wide, %g long, %g short of the ring", MINUTE_HAND_W, MINUTE_HAND_LEN, MINUTE_HAND_GAP);
    CHECK(near(HUB_R, 7.5f, 1e-4f), "hub %g", HUB_R);
    CHECK(near(SECOND_HAND_W, 2.55f, 1e-4f) && near(SECOND_HAND_LEN, 171.0f, 1e-4f) && near(SECOND_HAND_TAIL, 0.25f, 1e-6f) &&
          near(SECOND_CAP_R, 4.5f, 1e-4f), "seconds hand %g wide, %g long, tail %g, cap %g", SECOND_HAND_W,
          SECOND_HAND_LEN, SECOND_HAND_TAIL, SECOND_CAP_R);
    CHECK(near(MARK_FADE_NEAR, 6.0f, 1e-4f) && near(MARK_FADE_FAR, 15.0f, 1e-4f) && near(MARK_FADE_OPA, 0.25f, 1e-6f),
          "mark fade %g to %g, %g", MARK_FADE_NEAR, MARK_FADE_FAR, MARK_FADE_OPA);
    CHECK(near(NUMBER_FONT_PX, 39.0f, 1e-4f), "numbers %g px", NUMBER_FONT_PX);
    CHECK(near(SAFE_INSET, 9.0f, 1e-4f) && near(SAFE_CORNER_R, 72.0f, 1e-4f), "safe square inset %g radius %g",
          SAFE_INSET, SAFE_CORNER_R);
    CHECK(ANALOG_NUMBER_FONT == TextFont::ANALOG_39, "the numbers are the generated Lato SemiBold 39");
    printf("ok   the analog clock's sizes are the mockup's times 1.5\n");
}

// Distance from p to the ring's rounded square line (0 on it).
static float off_ring(AnalogPoint p)
{
    const float lo = MARK_INSET + MARK_CORNER_R;
    const float hi = TEXT_SCREEN - MARK_INSET - MARK_CORNER_R;
    float cx = std::fmin(std::fmax(p.x, lo), hi);
    float cy = std::fmin(std::fmax(p.y, lo), hi);
    return fabsf(hypotf(p.x - cx, p.y - cy) - MARK_CORNER_R) +
           ((p.x >= lo && p.x <= hi && p.y >= lo && p.y <= hi) ? 1e9f : 0.0f);
}

static void test_ring()
{
    for (int i = 0; i < RING_PLACES; i++) {
        AnalogPoint p = ring_place_point(i);
        CHECK(off_ring(p) < 0.01f, "place %d at (%.2f, %.2f) is %.3f px off the ring", i, p.x, p.y, off_ring(p));
    }
    AnalogPoint m0 = mark_point(0), m3 = mark_point(3), m6 = mark_point(6), m9 = mark_point(9);
    CHECK(near(m0.x, 240, 0.01f) && near(m0.y, 34.5f, 0.01f), "12 at (%.2f, %.2f)", m0.x, m0.y);
    CHECK(near(m3.x, 445.5f, 0.01f) && near(m3.y, 240, 0.01f), "3 at (%.2f, %.2f)", m3.x, m3.y);
    CHECK(near(m6.x, 240, 0.01f) && near(m6.y, 445.5f, 0.01f), "6 at (%.2f, %.2f)", m6.x, m6.y);
    CHECK(near(m9.x, 34.5f, 0.01f) && near(m9.y, 240, 0.01f), "9 at (%.2f, %.2f)", m9.x, m9.y);
    AnalogPoint p1 = ring_place_point(1);
    CHECK(p1.x > 240 && near(p1.y, 34.5f, 0.01f), "place 1 is right of 12 on the top (clockwise): (%.1f, %.1f)", p1.x, p1.y);
    // The 60 places are evenly spaced along the ring's length: walk the line in small steps.
    const int steps = 240000;
    std::vector<float> len(RING_PLACES, 0.0f);
    AnalogPoint prev = mark_ring_point(0.0f);
    for (int i = 1; i <= steps; i++) {
        AnalogPoint p = mark_ring_point((float)i / steps);
        len[(size_t)(i - 1) * RING_PLACES / steps] += hypotf(p.x - prev.x, p.y - prev.y);
        prev = p;
    }
    float total = 0;
    for (float l : len) {
        total += l;
    }
    CHECK(near(total, MARK_RING_LENGTH, 0.05f), "ring length %.2f, expected %.2f", total, MARK_RING_LENGTH);
    for (int i = 0; i < RING_PLACES; i++) {
        CHECK(near(len[i], total / RING_PLACES, 0.02f), "from place %d to the next: %.3f px, expected %.3f", i, len[i],
              total / RING_PLACES);
    }
    // 12 marks (every fifth place) and 48 divisions.
    int marks = 0, divisions = 0;
    for (int i = 0; i < RING_PLACES; i++) {
        (ring_place_is_mark(i) ? marks : divisions)++;
    }
    CHECK(marks == 12 && divisions == 48, "%d marks and %d divisions", marks, divisions);
    // The ticks: all the same, TICK_LEN long, centered on the ring, across it (along its normal); at 12, 3, 6 and
    // 9 that points to the center.
    for (int k = 0; k < MARK_COUNT; k++) {
        int i = k * 5;
        AnalogTick t = ring_tick(i);
        AnalogPoint p = ring_place_point(i);
        CHECK(near(analog_dist(t.a, t.b), TICK_LEN, 1e-3f), "tick %d is %.3f long", k, analog_dist(t.a, t.b));
        CHECK(near((t.a.x + t.b.x) / 2, p.x, 1e-3f) && near((t.a.y + t.b.y) / 2, p.y, 1e-3f), "tick %d off its place", k);
        // Across the ring: the points just beside the tick's middle along the ring are on it, the tick is square to them.
        AnalogPoint q0 = mark_ring_point((i - 0.01f) / RING_PLACES), q1 = mark_ring_point((i + 0.01f) / RING_PLACES);
        float dot = ((t.b.x - t.a.x) * (q1.x - q0.x) + (t.b.y - t.a.y) * (q1.y - q0.y)) /
                    (analog_dist(t.a, t.b) * analog_dist(q0, q1));
        CHECK(fabsf(dot) < 0.01f, "tick %d is not across the ring (cos %.4f)", k, dot);
    }
    for (int k = 0; k < MARK_COUNT; k += 3) {
        AnalogTick t = ring_tick(k * 5);
        float to_center = fabsf((t.b.x - t.a.x) * (ANALOG_CX - t.a.x) + (t.b.y - t.a.y) * (ANALOG_CY - t.a.y)) /
                          (analog_dist(t.a, t.b) * analog_dist(t.a, {ANALOG_CX, ANALOG_CY}));
        CHECK(near(to_center, 1.0f, 1e-4f), "tick %d does not point to the center", k);
    }
    // mark_ring_reach meets the ring.
    for (int i = 0; i < 720; i++) {
        float turn = i / 720.0f;
        AnalogPoint p = analog_on_circle(turn, mark_ring_reach(turn));
        CHECK(off_ring(p) < 0.01f, "the ring's reach at turn %.4f is %.3f off the ring", turn, off_ring(p));
    }
    printf("ok   60 places evenly along the ring from 12, clockwise: 12 ticks across it and 48 division dots\n");
}

static float turn_of(AnalogPoint p)
{
    float a = atan2f(p.x - ANALOG_CX, ANALOG_CY - p.y) / (2.0f * 3.14159265f);
    return (a < 0) ? a + 1.0f : a;
}

static void test_time_and_hands()
{
    AnalogPoint c = {ANALOG_CX, ANALOG_CY};
    CHECK(near(analog_hour_turn(10, 30), 10.5f / 12.0f, 1e-6f), "10:30 turn %g", analog_hour_turn(10, 30));
    CHECK(near(analog_hour_turn(22, 30), 10.5f / 12.0f, 1e-6f), "22:30 turn %g", analog_hour_turn(22, 30));
    AnalogFace f = analog_face(10, 30);
    CHECK(near(turn_of(f.hour_end), 10.5f / 12.0f, 1e-4f), "10:30's hour hand at turn %g", turn_of(f.hour_end));
    CHECK(near(turn_of(f.minute_end), 0.5f, 1e-4f), "10:30's minute hand at turn %g", turn_of(f.minute_end));
    AnalogFace three = analog_face(15, 0);
    CHECK(near(three.hour_end.x, ANALOG_CX + HOUR_HAND_LEN, 1e-3f) && near(three.hour_end.y, ANALOG_CY, 1e-3f),
          "3:00 hour hand ends at (%.2f, %.2f)", three.hour_end.x, three.hour_end.y);
    // The hour moves every minute, by 1/720 of a turn, with no jump at the hour.
    for (int t = 0; t < 12 * 60; t++) {
        float a = analog_hour_turn(t / 60, t % 60);
        float b = analog_hour_turn((t + 1) / 60, (t + 1) % 60);
        float step = b - a + ((t == 12 * 60 - 1) ? 1.0f : 0.0f);
        CHECK(near(step, 1.0f / 720.0f, 1e-5f), "hour step at %d:%02d is %g", t / 60, t % 60, step);
    }
    // Lengths: the hour hand always HOUR_HAND_LEN; the minute hand MINUTE_HAND_LEN, or MINUTE_HAND_GAP short of the
    // ring where the ring is closer.
    for (int t = 0; t < 12 * 60; t++) {
        AnalogFace g = analog_face(t / 60, t % 60);
        CHECK(near(analog_dist(c, g.hour_end), HOUR_HAND_LEN, 1e-3f), "%d:%02d hour hand %.3f long", t / 60, t % 60,
              analog_dist(c, g.hour_end));
        float tm = analog_minute_turn(t % 60);
        float want = fminf(MINUTE_HAND_LEN, mark_ring_reach(tm) - MINUTE_HAND_GAP);
        CHECK(near(analog_dist(c, g.minute_end), want, 1e-3f), "%d:%02d minute hand %.3f long, expected %.3f", t / 60,
              t % 60, analog_dist(c, g.minute_end), want);
        CHECK(mark_ring_reach(tm) - analog_dist(c, g.minute_end) >= MINUTE_HAND_GAP - 1e-3f,
              "%d:%02d minute hand within %g of the ring", t / 60, t % 60, MINUTE_HAND_GAP);
    }
    // The cap: with a hand longer than the ring allows it stops MINUTE_HAND_GAP short (on a side), and the full
    // length where the ring is far (a corner).
    CHECK(near(fminf(250.0f, mark_ring_reach(0.0f) - MINUTE_HAND_GAP), 205.5f - 18.0f, 1e-3f), "cap at 12");
    CHECK(mark_ring_reach(0.125f) - MINUTE_HAND_GAP > 230.0f, "the corner's reach %.2f", mark_ring_reach(0.125f));
    CHECK(near(analog_minute_hand_len(0.0f), MINUTE_HAND_LEN, 1e-4f), "the design's minute hand fits everywhere");
    // The seconds hand points at the second, SECOND_HAND_LEN long, every second.
    for (int sec = 0; sec < 60; sec++) {
        AnalogFace g = analog_face(10, 10, sec);
        float off = fabsf(turn_of(g.second_end) - sec / 60.0f);
        CHECK(near(analog_dist(c, g.second_end), SECOND_HAND_LEN, 1e-3f) && fminf(off, 1.0f - off) < 1e-4f,
              "second %d: the seconds hand at turn %g, %g long", sec, turn_of(g.second_end), analog_dist(c, g.second_end));
    }
    // Round ends: past the end along the hand, the cover goes on for half the width; to the side of the end,
    // round (a corner of the square end would be covered).
    AnalogPoint end = {ANALOG_CX + 100.0f, ANALOG_CY};
    float w = 4.0f;
    CHECK(analog_line_cover({end.x + 1.4f, ANALOG_CY}, c, end, w) == 1.0f, "the round end is missing");
    CHECK(analog_line_cover({end.x + w / 2 + 0.6f, ANALOG_CY}, c, end, w) == 0.0f, "the hand goes past its round end");
    CHECK(analog_line_cover({end.x + 1.6f, ANALOG_CY + 1.6f}, c, end, w) < 0.4f, "the end is square, not round");
    printf("ok   the hour moves on with the minutes; the minute hand stays %g short of the ring; the seconds hand "
           "points at the second\n", MINUTE_HAND_GAP);
}

// The hands' shapes at a few times: the plain hour and minute hands from the center to their round ends, the
// seconds hand's line with its tail and the cap, and the hub on top.
static void test_hand_shapes()
{
    struct Time {
        int h, m, s;
    } times[] = {{10, 10, 30}, {10, 41, 15}, {3, 0, 45}, {6, 30, 0}};
    AnalogPoint c = {ANALOG_CX, ANALOG_CY};
    for (const Time &t : times) {
        AnalogFace f = analog_face(t.h, t.m, t.s);
        struct Hand {
            const AnalogPart &part;
            float turn, len, w;
            const char *name;
        } hands[] = {
            {f.shape[0], analog_minute_turn(t.m), analog_minute_hand_len(analog_minute_turn(t.m)), MINUTE_HAND_W, "minute"},
            {f.shape[1], analog_hour_turn(t.h, t.m), HOUR_HAND_LEN, HOUR_HAND_W, "hour"},
        };
        for (const Hand &h : hands) {
            float a = h.turn * 2.0f * 3.14159265f;
            AnalogPoint u = {sinf(a), -cosf(a)};
            AnalogPoint side = {-u.y, u.x};
            const AnalogPart &p = h.part;
            AnalogPoint end = {c.x + u.x * h.len, c.y + u.y * h.len};
            CHECK(p.kind == AnalogPartKind::LINE && near(p.size, h.w, 1e-5f) && analog_dist(p.pt[0], c) < 1e-3f &&
                  analog_dist(p.pt[1], end) < 1e-3f, "%d:%02d %s hand from (%.1f, %.1f) to (%.1f, %.1f), %g wide", t.h,
                  t.m, h.name, p.pt[0].x, p.pt[0].y, p.pt[1].x, p.pt[1].y, p.size);
            // Drawn: its width all along, a round end past its end, nothing behind the center past the round end.
            auto width_at = [&](float along) {
                AnalogPoint q = {c.x + u.x * along, c.y + u.y * along};
                float in = 0.0f;
                for (float k = -15.0f; k <= 15.0f; k += 0.05f) {
                    in += analog_part_cover(p, {q.x + side.x * k, q.y + side.y * k}) * 0.05f;
                }
                return in;
            };
            for (float along : {h.len * 0.25f, h.len * 0.5f, h.len * 0.9f}) {
                CHECK(near(width_at(along), h.w + 0.0f, 0.3f), "%d:%02d %s hand %.2f wide at %.0f, expected %.2f", t.h,
                      t.m, h.name, width_at(along), along, h.w);
            }
            CHECK(width_at(h.len + h.w / 2.0f + 1.0f) < 0.05f && width_at(-h.w / 2.0f - 1.0f) < 0.05f,
                  "%d:%02d %s hand reaches past its round ends", t.h, t.m, h.name);
            CHECK(width_at(h.len + h.w / 4.0f) > 0.5f * h.w, "%d:%02d %s hand's end is not round", t.h, t.m, h.name);
        }
        // The seconds hand: a straight line from SECOND_HAND_TAIL of its length behind the center to its tip, and the
        // cap; the hub and the cap are on top (full white over the hands' joint).
        float as = t.s / 60.0f * 2.0f * 3.14159265f;
        AnalogPoint us = {sinf(as), -cosf(as)};
        const AnalogPart &sh = f.seconds[0];
        CHECK(sh.kind == AnalogPartKind::LINE && near(sh.size, SECOND_HAND_W, 1e-5f) &&
              analog_dist(sh.pt[0], {c.x - us.x * 0.25f * SECOND_HAND_LEN, c.y - us.y * 0.25f * SECOND_HAND_LEN}) < 1e-3f &&
              analog_dist(sh.pt[1], {c.x + us.x * SECOND_HAND_LEN, c.y + us.y * SECOND_HAND_LEN}) < 1e-3f,
              "%d:%02d:%02d seconds hand from (%.1f, %.1f) to (%.1f, %.1f)", t.h, t.m, t.s, sh.pt[0].x, sh.pt[0].y,
              sh.pt[1].x, sh.pt[1].y);
        CHECK(f.seconds[1].kind == AnalogPartKind::DISC && near(f.seconds[1].size, SECOND_CAP_R, 1e-5f) &&
              f.shape[2].kind == AnalogPartKind::DISC && near(f.shape[2].size, HUB_R, 1e-5f), "the hub or the cap");
        AnalogBox box = analog_shape_box(f);
        std::vector<uint8_t> cov((size_t)box.w * box.h);
        analog_shape_coverage(f, box, cov.data());
        int hub_holes = 0;
        for (int y = box.y; y < box.y + box.h; y++) {
            for (int x = box.x; x < box.x + box.w; x++) {
                if (analog_dist({x + 0.5f, y + 0.5f}, c) <= HUB_R - 1.0f) {
                    hub_holes += (cov[(size_t)(y - box.y) * box.w + (x - box.x)] != 255) ? 1 : 0;
                }
            }
        }
        CHECK(hub_holes == 0, "%d:%02d the hub has %d pixels that are not full white", t.h, t.m, hub_holes);
    }
    printf("ok   plain round ended hour and minute hands at their widths, a straight seconds hand with a 25%% tail and "
           "a cap, the hub on top\n");
}

static AnalogMarks s_marks;

// Whether number n's ink (fitted in on its own) would overlap the other's: then the two show as one label.
static bool inks_overlap(const AnalogFace &f)
{
    AnalogBounds b[ANALOG_NUMBERS];
    for (int n = 0; n < ANALOG_NUMBERS; n++) {
        AnalogPoint at = analog_fit_number(f.number_want[n], f.number_text[n], lookup);
        b[n] = analog_text_place(at, ANALOG_NUMBER_FONT, f.number_text[n], lookup).bounds;
    }
    return b[0].x0 < b[1].x1 && b[1].x0 < b[0].x1 && b[0].y0 < b[1].y1 && b[1].y0 < b[0].y1;
}

// The fit's rule for a label wanted at want and drawn at at: its ink inside the safe square, centered on at, on the
// line from want to the center, and no further in than needed.
static void check_fitted(const char *what, int t, AnalogPoint want, AnalogPoint at, const char *text, int *moved)
{
    AnalogTextPlace tp = analog_text_place(at, ANALOG_NUMBER_FONT, text, lookup);
    CHECK(tp.ink && analog_bounds_in_safe(tp.bounds), "%d:%02d %s %s leaves the safe square", t / 60, t % 60, what, text);
    CHECK(near((tp.bounds.x0 + tp.bounds.x1) / 2, at.x, 0.51f) && near((tp.bounds.y0 + tp.bounds.y1) / 2, at.y, 0.51f),
          "%d:%02d %s %s not centered on its point", t / 60, t % 60, what, text);
    float cross = (at.x - want.x) * (ANALOG_CY - want.y) - (at.y - want.y) * (ANALOG_CX - want.x);
    CHECK(fabsf(cross) < 1e-2f * fmaxf(analog_dist(want, {ANALOG_CX, ANALOG_CY}), 1.0f), "%d:%02d %s %s moved off the "
          "line to the center", t / 60, t % 60, what, text);
    if (analog_dist(at, want) > 1e-3f) {
        (*moved)++;
        float step = analog_dist(want, {ANALOG_CX, ANALOG_CY}) / 200.0f;
        AnalogPoint back = {at.x + (want.x - at.x) * step / analog_dist(at, want),
                            at.y + (want.y - at.y) * step / analog_dist(at, want)
                           };
        AnalogTextPlace bp = analog_text_place(back, ANALOG_NUMBER_FONT, text, lookup);
        CHECK(!analog_bounds_in_safe(bp.bounds), "%d:%02d %s %s moved further in than needed", t / 60, t % 60, what,
              text);
    }
}

static void test_numbers()
{
    // The hour (1 to 12, the floor of the hour) on its mark, the minute with no leading zero on its place, and the
    // merged label with two digit minutes.
    struct Case {
        int h, m;
        const char *hour, *minute, *merged;
    } cases[] = {
        {0, 0, "12", "0", "12:00"}, {0, 1, "12", "1", "12:01"}, {9, 5, "9", "5", "9:05"}, {10, 41, "10", "41", "10:41"},
        {10, 49, "10", "49", "10:49"}, {10, 50, "10", "50", "10:50"}, {12, 9, "12", "9", "12:09"},
        {13, 59, "1", "59", "1:59"}, {23, 10, "11", "10", "11:10"},
    };
    for (const Case &k : cases) {
        AnalogFace f = analog_face(k.h, k.m);
        CHECK(strcmp(f.number_text[0], k.hour) == 0 && strcmp(f.number_text[1], k.minute) == 0 &&
              strcmp(f.merged_text, k.merged) == 0, "%d:%02d shows %s and %s, merged %s", k.h, k.m, f.number_text[0],
              f.number_text[1], f.merged_text);
        CHECK(f.minute_place == k.m && f.hour_place == (k.h % 12) * 5, "%d:%02d places %d and %d", k.h, k.m,
              f.hour_place, f.minute_place);
        AnalogPoint hp = mark_point(k.h % 12);
        CHECK(near(f.number_want[0].x, hp.x, 1e-3f) && near(f.number_want[0].y, hp.y, 1e-3f), "%d:%02d hour number "
              "not on its mark", k.h, k.m);
        AnalogPoint mp = ring_place_point(k.m);
        CHECK(near(f.number_want[1].x, mp.x, 1e-3f) && near(f.number_want[1].y, mp.y, 1e-3f), "%d:%02d minute number "
              "not on its place", k.h, k.m);
        for (int i = 0; i < RING_PLACES; i++) {
            bool shown = (i != k.m) && (i != (k.h % 12) * 5);
            CHECK(analog_shows_mark(f, i) == shown, "%d:%02d place %d shown %d", k.h, k.m, i, analog_shows_mark(f, i));
        }
    }
    // 10:41: the hour sits on the 10's mark (in place of its tick) and the minute on its place, apart.
    {
        AnalogFace f = analog_face(10, 41);
        analog_marks(f, lookup, &s_marks);
        CHECK(s_marks.numbers == 2, "10:41 merged");
        CHECK(analog_dist(s_marks.number_at[0], mark_point(10)) < 1e-3f, "10:41 hour at (%.1f, %.1f), the mark at "
              "(%.1f, %.1f)", s_marks.number_at[0].x, s_marks.number_at[0].y, mark_point(10).x, mark_point(10).y);
        CHECK(analog_dist(s_marks.number_at[1], ring_place_point(41)) < 1e-3f, "10:41 minute not on its place");
        CHECK(!analog_shows_mark(f, 50) && !analog_shows_mark(f, 41) && analog_shows_mark(f, 45), "10:41 marks shown");
        CHECK(strcmp(analog_number_text(f, s_marks, 0), "10") == 0 && strcmp(analog_number_text(f, s_marks, 1), "41") == 0,
              "10:41 shows %s and %s", analog_number_text(f, s_marks, 0), analog_number_text(f, s_marks, 1));
    }
    // 10:49: the two would overlap, so one "10:49" at the middle of the two places.
    {
        AnalogFace f = analog_face(10, 49);
        analog_marks(f, lookup, &s_marks);
        AnalogPoint a = analog_fit_number(f.number_want[0], f.number_text[0], lookup);
        AnalogPoint b = analog_fit_number(f.number_want[1], f.number_text[1], lookup);
        AnalogPoint mid = {(a.x + b.x) / 2.0f, (a.y + b.y) / 2.0f};
        CHECK(s_marks.numbers == 1 && strcmp(analog_number_text(f, s_marks, 0), "10:49") == 0, "10:49 not merged");
        CHECK(analog_dist(s_marks.number_at[0], analog_fit_number(mid, "10:49", lookup)) < 1e-3f, "10:49 label not at the "
              "middle of the two places");
        CHECK(!analog_shows_mark(f, 50) && !analog_shows_mark(f, 49), "10:49 shows a tick or dot under the label");
        int pics = 0;
        for (int p = 0; p < s_marks.count; p++) {
            pics += (s_marks.pic[p].numbers != 0) ? 1 : 0;
            CHECK(s_marks.pic[p].numbers == 0 || s_marks.pic[p].numbers == 1, "10:49 picture %d numbers %d", p,
                  s_marks.pic[p].numbers);
        }
        CHECK(pics == 1, "10:49 the label is in %d pictures", pics);
    }
    // The exact switch points: for each hour the minutes that show one label (12 o'clock also at :59, as 12:59's
    // minute is next to the 12). Outside them, the two numbers.
    struct Span {
        int from, to;
    };
    const Span merged[12][2] = {
        {{0, 1}, {59, 59}}, {{5, 5}, {-1, -1}}, {{9, 11}, {-1, -1}}, {{14, 16}, {-1, -1}}, {{19, 21}, {-1, -1}},
        {{24, 26}, {-1, -1}}, {{29, 31}, {-1, -1}}, {{34, 36}, {-1, -1}}, {{39, 41}, {-1, -1}}, {{44, 46}, {-1, -1}},
        {{49, 51}, {-1, -1}}, {{54, 56}, {-1, -1}},
    };
    int moved = 0, merged_count = 0;
    for (int t = 0; t < 12 * 60; t++) {
        int h = t / 60, mi = t % 60;
        bool want_merged = false;
        for (const Span &sp : merged[h]) {
            want_merged |= (mi >= sp.from && mi <= sp.to);
        }
        AnalogFace f = analog_face(h, mi);
        analog_marks(f, lookup, &s_marks);
        bool is_merged = s_marks.numbers == 1;
        merged_count += is_merged ? 1 : 0;
        CHECK(is_merged == want_merged, "%d:%02d merged %d, expected %d", h, mi, is_merged, want_merged);
        CHECK(is_merged == inks_overlap(f), "%d:%02d merged %d but the inks overlap %d", h, mi, is_merged,
              inks_overlap(f));
        // Every minute, each label inside the safe square, fitted by the rule: the numbers from their places, the
        // merged label from the middle of the two.
        if (is_merged) {
            AnalogPoint a = analog_fit_number(f.number_want[0], f.number_text[0], lookup);
            AnalogPoint b = analog_fit_number(f.number_want[1], f.number_text[1], lookup);
            check_fitted("label", t, {(a.x + b.x) / 2.0f, (a.y + b.y) / 2.0f}, s_marks.number_at[0], f.merged_text, &moved);
            CHECK(strchr(f.merged_text, ':') != nullptr && strlen(strchr(f.merged_text, ':')) == 3, "%d:%02d label %s",
                  h, mi, f.merged_text);
        } else {
            for (int n = 0; n < ANALOG_NUMBERS; n++) {
                check_fitted("number", t, f.number_want[n], s_marks.number_at[n], f.number_text[n], &moved);
                CHECK(f.number_text[n][0] != '0' || f.number_text[n][1] == '\0', "%d:%02d leading zero in %s", h, mi,
                      f.number_text[n]);
            }
        }
    }
    // The fit itself, on numbers placed past the safe square: it moves each in along the line to the center, just
    // far enough.
    AnalogPoint outside[] = {{240.0f, 12.0f}, {470.0f, 240.0f}, {30.0f, 30.0f}, {455.0f, 440.0f}};
    for (AnalogPoint want : outside) {
        const char *texts[] = {"59", "10:49"};
        for (const char *text : texts) {
            AnalogTextPlace wp = analog_text_place(want, ANALOG_NUMBER_FONT, text, lookup);
            CHECK(!analog_bounds_in_safe(wp.bounds), "(%.0f, %.0f) already fits", want.x, want.y);
            int m = 0;
            check_fitted("fit", 0, want, analog_fit_number(want, text, lookup), text, &m);
            CHECK(m == 1, "(%.0f, %.0f) %s did not move", want.x, want.y, text);
        }
    }
    printf("ok   the hour number on its mark, the minute on its place, no leading zero; one H:MM label when they would "
           "overlap (%d minutes of 720, switch points pinned); every label inside the safe square (%d moved in)\n",
           merged_count, moved);
}

// Draws picture p's coverage on the whole screen.
static void draw_on_screen(const AnalogFace &f, const AnalogMarks &m, const AnalogPicture &p, std::vector<uint8_t> &screen)
{
    AnalogPicture all = p;
    all.box = {0, 0, TEXT_SCREEN, TEXT_SCREEN};
    analog_mark_coverage(f, m, all, screen.data(), lookup);
}

static void test_mark_pictures()
{
    std::vector<uint8_t> screen((size_t)TEXT_SCREEN * TEXT_SCREEN);
    std::vector<uint8_t> cov;
    int merged_minutes = 0;
    for (int t = 0; t < 12 * 60; t += 1) {
        AnalogFace f = analog_face(t / 60, t % 60);
        analog_marks(f, lookup, &s_marks);
        const AnalogMarks &m = s_marks;
        CHECK(m.count >= 1 && m.count <= ANALOG_PICTURES_MAX, "%d:%02d %d pictures", t / 60, t % 60, m.count);
        // Every shown tick or dot and each number or the label in exactly one picture; the hour's and the minute's
        // places in none.
        uint64_t seen = 0;
        int numbers = 0;
        bool dup = false;
        for (int p = 0; p < m.count; p++) {
            dup |= (seen & m.pic[p].marks) != 0;
            seen |= m.pic[p].marks;
            numbers += __builtin_popcount(m.pic[p].numbers);
            merged_minutes += (m.pic[p].numbers != 0 && m.pic[p].marks != 0) ? 1 : 0;
        }
        uint64_t want = ((uint64_t)1 << RING_PLACES) - 1;
        want &= ~((uint64_t)1 << f.minute_place);
        want &= ~((uint64_t)1 << f.hour_place);
        CHECK(!dup && seen == want && numbers == m.numbers, "%d:%02d marks %llx numbers %d of %d", t / 60, t % 60,
              (unsigned long long)seen, numbers, m.numbers);
        // No two boxes overlap, so no picture's shadow falls on another's white.
        for (int a = 0; a < m.count; a++) {
            for (int b = a + 1; b < m.count; b++) {
                CHECK(!analog_boxes_touch(m.pic[a].box, m.pic[b].box), "%d:%02d pictures %d and %d overlap", t / 60,
                      t % 60, a, b);
            }
        }
        if ((t % 17) != 0 && t != 10 * 60 + 50 && t != 10 * 60 + 49 && t != 11 * 60 + 58) {
            continue;
        }
        // Drawn on the whole screen, each picture stays inside its box (less the shadow's room), and drawn in its
        // box it is the same; it peaks at full white with a number in it, else at its marks' opacity.
        for (int p = 0; p < m.count; p++) {
            const AnalogBox &b = m.pic[p].box;
            int want_peak = (m.pic[p].numbers != 0) ? 255 : 0;
            for (int i = 0; i < RING_PLACES; i++) {
                if ((m.pic[p].marks >> i) & 1) {
                    want_peak = (m.mark_opa[i] > want_peak) ? m.mark_opa[i] : want_peak;
                }
            }
            draw_on_screen(f, m, m.pic[p], screen);
            cov.assign((size_t)b.w * b.h, 0);
            analog_mark_coverage(f, m, m.pic[p], cov.data(), lookup);
            int outside = 0, differ = 0, peak = 0;
            for (int y = 0; y < TEXT_SCREEN; y++) {
                for (int x = 0; x < TEXT_SCREEN; x++) {
                    int v = screen[(size_t)y * TEXT_SCREEN + x];
                    bool in = x >= b.x && x < b.x + b.w - SHADOW_DX && y >= b.y && y < b.y + b.h - SHADOW_DY;
                    outside += (!in && v != 0) ? 1 : 0;
                    if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) {
                        differ += (cov[(size_t)(y - b.y) * b.w + (x - b.x)] != v) ? 1 : 0;
                    }
                    peak = (v > peak) ? v : peak;
                }
            }
            CHECK(outside == 0 && differ == 0 && peak == want_peak, "%d:%02d picture %d: %d outside, %d differ, peak %d "
                  "(expected %d)", t / 60, t % 60, p, outside, differ, peak, want_peak);
        }
    }
    CHECK(merged_minutes > 0, "a number never shares a picture with a tick or dot");
    // Every tick and dot is at its opacity at its middle (full away from the numbers).
    AnalogFace f = analog_face(1, 30);
    analog_marks(f, lookup, &s_marks);
    for (int p = 0; p < s_marks.count; p++) {
        if (s_marks.pic[p].numbers != 0) {
            continue;
        }
        int i = __builtin_ctzll(s_marks.pic[p].marks);
        std::fill(screen.begin(), screen.end(), 0);
        draw_on_screen(f, s_marks, s_marks.pic[p], screen);
        AnalogPoint c = ring_place_point(i);
        int v = screen[(size_t)floorf(c.y) * TEXT_SCREEN + (size_t)floorf(c.x)];
        CHECK(v == s_marks.mark_opa[i], "place %d is %d at its middle, not %d", i, v, s_marks.mark_opa[i]);
    }
    printf("ok   the marks as small pictures: every tick, dot and number once, no boxes overlapping, white at each "
           "mark's opacity\n");
}

// Ticks and dots near a number fade: within MARK_FADE_NEAR of its ink at MARK_FADE_OPA, easing to full at
// MARK_FADE_FAR; far ones full. Their shadow fades with them.
static void test_mark_fade()
{
    CHECK(near(analog_mark_fade(0.0f), 0.25f, 1e-6f) && near(analog_mark_fade(6.0f), 0.25f, 1e-6f) &&
          near(analog_mark_fade(15.0f), 1.0f, 1e-6f) && near(analog_mark_fade(40.0f), 1.0f, 1e-6f) &&
          near(analog_mark_fade(10.5f), 0.625f, 1e-4f), "the fade curve: %g %g %g", analog_mark_fade(6.0f),
          analog_mark_fade(10.5f), analog_mark_fade(15.0f));
    for (float d = 6.0f; d < 15.0f; d += 0.5f) {
        CHECK(analog_mark_fade(d + 0.5f) >= analog_mark_fade(d), "the fade goes down at %g", d);
    }
    // At 10:41 the hour 10 sits on its mark and 41 on its place: the dots beside 41 (places 40 and 42) and the
    // ticks or dots beside 10 are faded, the 3 o'clock tick (far from both) is full.
    int faded_near = 0;
    int checked = 0;
    const int times[][2] = {{10, 41}, {3, 0}, {10, 10}, {6, 31}};
    for (const auto &tm : times) {
        AnalogFace f = analog_face(tm[0], tm[1]);
        analog_marks(f, lookup, &s_marks);
        AnalogBounds box[ANALOG_NUMBERS];
        for (int n = 0; n < s_marks.numbers; n++) {
            box[n] = analog_text_place(s_marks.number_at[n], ANALOG_NUMBER_FONT, analog_number_text(f, s_marks, n),
                                       lookup).bounds;
        }
        for (int i = 0; i < RING_PLACES; i++) {
            if (!analog_shows_mark(f, i)) {
                continue;
            }
            float d = 1e9f;
            for (int n = 0; n < s_marks.numbers; n++) {
                d = fminf(d, analog_mark_box_dist(i, box[n]));
            }
            int want = (int)(analog_mark_fade(d) * 255.0f + 0.5f);
            CHECK(s_marks.mark_opa[i] == want, "%d:%02d place %d is %d from a number, opacity %d, expected %d", tm[0],
                  tm[1], i, (int)d, s_marks.mark_opa[i], want);
            if (d <= MARK_FADE_NEAR) {
                faded_near++;
                CHECK(s_marks.mark_opa[i] == 64, "%d:%02d place %d next to a number is %d, not 25%%", tm[0], tm[1], i,
                      s_marks.mark_opa[i]);
            }
            if (d >= MARK_FADE_FAR) {
                CHECK(s_marks.mark_opa[i] == 255, "%d:%02d place %d far from the numbers is %d", tm[0], tm[1], i,
                      s_marks.mark_opa[i]);
            }
            checked++;
        }
    }
    CHECK(faded_near > 0, "no mark sits next to a number");
    AnalogFace f = analog_face(10, 41);
    analog_marks(f, lookup, &s_marks);
    CHECK(s_marks.mark_opa[40] < 255 && s_marks.mark_opa[42] < 255, "the dots beside 41: %d %d", s_marks.mark_opa[40],
          s_marks.mark_opa[42]);
    CHECK(s_marks.mark_opa[15] == 255 && s_marks.mark_opa[30] == 255, "3 and 6 o'clock ticks at 10:41: %d %d",
          s_marks.mark_opa[15], s_marks.mark_opa[30]);
    // Drawn and finished: a faded tick's white and its shadow are both at its opacity (one shadow, faded with it).
    int faded_tick = -1;
    for (int i = 0; i < RING_PLACES; i += 5) {
        if (analog_shows_mark(f, i) && s_marks.mark_opa[i] < 255) {
            faded_tick = i;
        }
    }
    if (faded_tick < 0) {
        f = analog_face(3, 0);
        analog_marks(f, lookup, &s_marks);
        for (int i = 0; i < RING_PLACES; i += 5) {
            if (analog_shows_mark(f, i) && s_marks.mark_opa[i] < 255) {
                faded_tick = i;
            }
        }
    }
    CHECK(faded_tick >= 0, "no faded tick to draw");
    if (faded_tick >= 0) {
        for (int p = 0; p < s_marks.count; p++) {
            if (((s_marks.pic[p].marks >> faded_tick) & 1) == 0) {
                continue;
            }
            const AnalogBox &b = s_marks.pic[p].box;
            std::vector<uint8_t> cov((size_t)b.w * b.h);
            analog_mark_coverage(f, s_marks, s_marks.pic[p], cov.data(), lookup);
            AnalogPoint c = ring_place_point(faded_tick);
            int col = (int)floorf(c.x) - b.x, row = (int)floorf(c.y) - b.y;
            int v = cov[(size_t)row * b.w + col];
            CHECK(v == s_marks.mark_opa[faded_tick], "the faded tick %d is %d at its middle, expected %d", faded_tick, v,
                  s_marks.mark_opa[faded_tick]);
            int g = -1, a = -1;
            analog_finish(cov.data(), b.w, b.h, [&](int cc, int rr, int gg, int aa) {
                if (cc == col && rr == row) {
                    g = gg;
                    a = aa;
                }
            });
            CHECK(a < 255 && a >= v, "the faded tick's pixel: alpha %d (white %d)", a, v);
        }
    }
    printf("ok   ticks and dots within %g px of a number's ink at 25%%, easing to full at %g px (%d checked, %d next to "
           "a number)\n", MARK_FADE_NEAR, MARK_FADE_FAR, checked, faded_near);
}

static void test_one_shadow()
{
    // Where the white is solid the pixel is pure white at full opacity even where parts overlap (the hands at the
    // hub; a number over a dot): no part shadows another. Beside it, the shadow is black at the text's shadow
    // opacity, SHADOW_DX right and SHADOW_DY down.
    struct Pic {
        AnalogBox box;
        std::vector<uint8_t> cov;
    };
    std::vector<Pic> pics;
    AnalogFace f = analog_face(10, 41);
    Pic hands{analog_shape_box(f), {}};
    hands.cov.resize((size_t)hands.box.w * hands.box.h);
    analog_shape_coverage(f, hands.box, hands.cov.data());
    pics.push_back(hands);
    analog_marks(f, lookup, &s_marks);
    for (int p = 0; p < s_marks.count; p++) {
        if (s_marks.pic[p].numbers != 0) {
            Pic n{s_marks.pic[p].box, {}};
            n.cov.resize((size_t)n.box.w * n.box.h);
            analog_mark_coverage(f, s_marks, s_marks.pic[p], n.cov.data(), lookup);
            pics.push_back(n);
        }
    }
    for (Pic &pc : pics) {
        const AnalogBox &box = pc.box;
        const std::vector<uint8_t> &cov = pc.cov;
        std::vector<uint8_t> gray(cov.size()), alpha(cov.size());
        analog_finish(cov.data(), box.w, box.h, [&](int col, int row, int g, int a) {
            gray[(size_t)row * box.w + col] = (uint8_t)g;
            alpha[(size_t)row * box.w + col] = (uint8_t)a;
        });
        int solid = 0, shadow_only = 0, bad = 0;
        for (int row = 0; row < box.h; row++) {
            for (int col = 0; col < box.w; col++) {
                size_t i = (size_t)row * box.w + col;
                int src = (col >= SHADOW_DX && row >= SHADOW_DY) ? cov[i - SHADOW_DY * box.w - SHADOW_DX] : 0;
                if (cov[i] == 255) {
                    solid++;
                    bad += (gray[i] != 255 || alpha[i] != 255) ? 1 : 0;
                } else if (cov[i] == 0 && src == 255) {
                    shadow_only++;
                    bad += (gray[i] != 0 || alpha[i] != OPA_SHADOW) ? 1 : 0;
                } else if (cov[i] == 0 && src == 0) {
                    bad += (alpha[i] != 0) ? 1 : 0;
                }
            }
        }
        CHECK(solid > 50 && shadow_only > 20 && bad == 0, "solid %d, shadow only %d, wrong %d", solid, shadow_only, bad);
        // The same in place, into the overlay's planes (alpha 0..32), as Aerials draws it.
        std::vector<uint8_t> a32(cov);
        std::vector<uint16_t> col565((size_t)box.w * box.h);
        analog_finish_planes(box.w, box.h, col565.data(), a32.data(), 32);
        int diff = 0;
        for (size_t i = 0; i < a32.size(); i++) {
            diff += (a32[i] != (alpha[i] * 32 + 127) / 255 || col565[i] != analog_gray565(gray[i])) ? 1 : 0;
        }
        CHECK(diff == 0, "%d pixels differ when drawn in place", diff);
    }
    // The hands are full white all along their middle line, every minute (no fade anywhere on them).
    for (int t = 0; t < 12 * 60; t += 7) {
        AnalogFace g = analog_face(t / 60, t % 60);
        AnalogBox box = analog_shape_box(g);
        std::vector<uint8_t> cov((size_t)box.w * box.h);
        analog_shape_coverage(g, box, cov.data());
        int faded = 0;
        AnalogPoint ends[] = {g.hour_end, g.minute_end};
        for (AnalogPoint e : ends) {
            for (float u = 0.0f; u <= 1.0f; u += 0.01f) {
                float x = ANALOG_CX + (e.x - ANALOG_CX) * u;
                float y = ANALOG_CY + (e.y - ANALOG_CY) * u;
                int col = (int)floorf(x) - box.x, row = (int)floorf(y) - box.y;
                // A pixel whose center is within 0.5 px of the middle line is fully inside a hand 3.75 px or wider.
                if (fabsf((col + box.x + 0.5f - ANALOG_CX) * (e.y - ANALOG_CY) - (row + box.y + 0.5f - ANALOG_CY) *
                          (e.x - ANALOG_CX)) / analog_dist(e, {ANALOG_CX, ANALOG_CY}) < 0.5f) {
                    faded += (cov[(size_t)row * box.w + col] != 255) ? 1 : 0;
                }
            }
        }
        CHECK(faded == 0, "%d:%02d: %d hand pixels on the middle line are not full white", t / 60, t % 60, faded);
    }
    // The seconds hand drawn over the hands' picture looks as one picture of everything with one shadow: composite
    // the shape's picture, then the seconds' bands, over a few backgrounds, and compare with one picture of the
    // shape and the seconds together, finished once. Where the hour or minute hand is white the seconds hand's
    // shadow never darkens it.
    struct Time {
        int h, m, s;
    } times[] = {{10, 10, 30}, {10, 41, 15}, {3, 0, 45}, {12, 0, 0}, {9, 45, 47}, {6, 31, 32}};
    for (const Time &tm : times) {
        AnalogFace g = analog_face(tm.h, tm.m, tm.s);
        const int N = TEXT_SCREEN;
        std::vector<uint8_t> union_cov((size_t)N * N), shape_cov((size_t)N * N);
        AnalogBox all = {0, 0, N, N};
        AnalogCanvas cv = {all, union_cov.data()};
        for (const AnalogPart &p : g.shape) {
            analog_part(cv, p);
        }
        for (const AnalogPart &p : g.seconds) {
            analog_part(cv, p);
        }
        analog_shape_coverage(g, all, shape_cov.data());
        std::vector<float> want_g((size_t)N * N), want_a((size_t)N * N);
        analog_finish(union_cov.data(), N, N, [&](int col, int row, int gr, int a) {
            want_g[(size_t)row * N + col] = gr / 255.0f;
            want_a[(size_t)row * N + col] = a / 255.0f;
        });
        // The shape's picture in its box, finished alone, as both apps draw it.
        AnalogBox box = analog_shape_box(g);
        std::vector<uint8_t> cov((size_t)box.w * box.h);
        analog_shape_coverage(g, box, cov.data());
        std::vector<float> shape_g((size_t)N * N, 0.0f), shape_a((size_t)N * N, 0.0f);
        analog_finish(cov.data(), box.w, box.h, [&](int col, int row, int gr, int a) {
            shape_g[(size_t)(box.y + row) * N + box.x + col] = gr / 255.0f;
            shape_a[(size_t)(box.y + row) * N + box.x + col] = a / 255.0f;
        });
        AnalogSeconds sec;
        analog_seconds_bands(g, &sec);
        std::vector<float> sec_g((size_t)N * N, 0.0f), sec_a((size_t)N * N, 0.0f);
        int overlap = 0;
        for (int i = 0; i < sec.count; i++) {
            const AnalogBox &b = sec.band[i];
            for (int j = i + 1; j < sec.count; j++) {
                overlap += analog_boxes_touch(b, sec.band[j]) ? 1 : 0;
            }
            analog_seconds_pixels(g, b, [&](int col, int row, int gr, int a) {
                sec_g[(size_t)(b.y + row) * N + b.x + col] = gr / 255.0f;
                sec_a[(size_t)(b.y + row) * N + b.x + col] = a / 255.0f;
            });
        }
        CHECK(overlap == 0, "%d:%02d:%02d %d seconds bands overlap", tm.h, tm.m, tm.s, overlap);
        float worst = 0.0f;
        int darkened = 0, missing = 0;
        const float backs[] = {0.0f, 0.5f, 1.0f};
        for (int y = 0; y < N; y++) {
            for (int x = 0; x < N; x++) {
                size_t i = (size_t)y * N + x;
                for (float v : backs) {
                    float one = want_a[i] * want_g[i] + (1.0f - want_a[i]) * v;
                    float two = shape_a[i] * shape_g[i] + (1.0f - shape_a[i]) * v;
                    two = sec_a[i] * sec_g[i] + (1.0f - sec_a[i]) * two;
                    worst = fmaxf(worst, fabsf(one - two));
                    if (shape_cov[i] == 255) {
                        darkened += (two < 1.0f - 1.5f / 255.0f) ? 1 : 0;
                    }
                }
                // Every pixel the seconds change is in a band.
                bool changes = fabsf(want_a[i] - shape_a[i]) > 2.0f / 255.0f || fabsf(want_g[i] - shape_g[i]) > 2.0f / 255.0f;
                missing += (changes && sec_a[i] == 0.0f) ? 1 : 0;
            }
        }
        CHECK(worst <= 2.5f / 255.0f && darkened == 0 && missing == 0,
              "%d:%02d:%02d the hands in two pictures differ from one by %.4f, %d white hand pixels darkened, %d changed "
              "pixels outside the bands", tm.h, tm.m, tm.s, worst, darkened, missing);
    }
    printf("ok   one shadow for the hands and hub, one for each mark picture: solid white where parts overlap, black at "
           "%d beside it; the hands full white along their length; the seconds' bands over the hands look as one "
           "picture with one shadow\n", OPA_SHADOW);
}

static void test_boxes_and_memory()
{
    std::vector<uint8_t> screen((size_t)TEXT_SCREEN * TEXT_SCREEN);
    for (int t = 0; t < 12 * 60; t += 13) {
        AnalogFace f = analog_face(t / 60, t % 60);
        AnalogBox all = {0, 0, TEXT_SCREEN, TEXT_SCREEN};
        analog_shape_coverage(f, all, screen.data());
        AnalogBox b = analog_shape_box(f);
        int outside = 0;
        for (int y = 0; y < TEXT_SCREEN; y++) {
            for (int x = 0; x < TEXT_SCREEN; x++) {
                bool in = x >= b.x && x < b.x + b.w - SHADOW_DX && y >= b.y && y < b.y + b.h - SHADOW_DY;
                outside += (!in && screen[(size_t)y * TEXT_SCREEN + x] != 0) ? 1 : 0;
            }
        }
        CHECK(outside == 0, "%d:%02d: %d hand pixels outside their box", t / 60, t % 60, outside);
    }
    // Aerials: the middle slot is reserved once for the larger of the center clock and the largest hands picture,
    // so the hands must not grow it; each picture is drawn in the 480x200 ARGB8888 snapshot buffer (384000 bytes).
    size_t shape = 3 * analog_shape_max_pixels() + 4 * (size_t)analog_shape_max_h();
    CHECK(shape <= video::overlay_block_bytes(480, 200), "the largest hands picture (%zu) is more than the center "
          "clock's block, so the reserve grows", shape);
    // The marks are one overlay group, reserved once for the largest minute's. The earlier analog design kept its
    // marks in four strips of 54418 bytes; this one must not take more.
    size_t marks = analog_marks_max_bytes(lookup, sizeof(video::OverlayImage), [](const AnalogBox & b) {
        return video::overlay_block_bytes(b.w, b.h);
    }, &s_marks);
    CHECK(marks <= 54418, "the marks group takes %zu bytes, more than the earlier design's 54418", marks);
    CHECK(((sizeof(AnalogMarks) + 7) & ~(size_t)7) + marks <= 480 * 200 * 4, "the marks do not fit the snapshot buffer");
    // The seconds hand: one overlay group reserved once for the largest second's bands, small next to the hands;
    // every second's ink and shadow inside its bands, and the bands inside the snapshot buffer.
    size_t seconds = analog_seconds_max_bytes(sizeof(video::OverlayImage), [](const AnalogBox & b) {
        return video::overlay_block_bytes(b.w, b.h);
    });
    CHECK(seconds <= 20 * 1024, "the seconds hand takes %zu bytes, more than 20 KB", seconds);
    for (int sec = 0; sec < 60; sec += 1) {
        AnalogFace f = analog_face(4, 20, sec);
        AnalogBox all = {0, 0, TEXT_SCREEN, TEXT_SCREEN};
        std::fill(screen.begin(), screen.end(), 0);
        AnalogCanvas cv = {all, screen.data()};
        for (const AnalogPart &p : f.seconds) {
            analog_part(cv, p);
        }
        AnalogSeconds sc;
        analog_seconds_bands(f, &sc);
        int outside = 0;
        for (int y = 0; y < TEXT_SCREEN; y++) {
            for (int x = 0; x < TEXT_SCREEN; x++) {
                // The ink at (x, y), and the shadow it casts at (x + SHADOW_DX, y + SHADOW_DY).
                if (screen[(size_t)y * TEXT_SCREEN + x] == 0) {
                    continue;
                }
                int pts[2][2] = {{x, y}, {x + SHADOW_DX, y + SHADOW_DY}};
                for (auto &pt : pts) {
                    if (pt[0] >= TEXT_SCREEN || pt[1] >= TEXT_SCREEN) {
                        continue;
                    }
                    bool in = false;
                    for (int i = 0; i < sc.count; i++) {
                        const AnalogBox &b = sc.band[i];
                        in |= pt[0] >= b.x && pt[0] < b.x + b.w && pt[1] >= b.y && pt[1] < b.y + b.h;
                    }
                    outside += in ? 0 : 1;
                }
            }
        }
        CHECK(outside == 0, "second %d: %d ink or shadow pixels outside the seconds' bands", sec, outside);
    }
    CHECK(((sizeof(AnalogSeconds) + 7) & ~(size_t)7) + seconds <= 480 * 200 * 4, "the seconds do not fit the snapshot buffer");
    // Album Clock fits it in the four read slots (128 KB each): the seconds after the marks in the marks slot.
    namespace ph = esp_brookesia::apps::photos;
    size_t album_marks = ph::analog_marks_slot_bytes(40);
    size_t album_seconds = ph::analog_seconds_slot_bytes(40);
    CHECK(ph::analog_fits(4, 128 * 1024, album_marks, album_seconds),
          "the analog clock does not fit the lent slots: marks %zu, seconds %zu, half %zu", album_marks, album_seconds,
          ph::analog_piece_max_bytes());
    CHECK(!ph::analog_fits(3, 128 * 1024, album_marks, album_seconds), "fits with only 3 slots");
    CHECK(!ph::analog_fits(4, 128 * 1024, 128 * 1024 - album_seconds + 8, album_seconds),
          "fits with the seconds past the marks slot's end");
    printf("ok   every minute's pictures stay in their boxes; hands at most %zu bytes (the center clock's block is %zu), "
           "the marks group at most %zu (was 54418), the seconds at most %zu; Album Clock's marks and seconds %zu of "
           "131072\n", shape, video::overlay_block_bytes(480, 200), marks, seconds,
           ph::analog_seconds_at(album_marks) + album_seconds);
}

static void test_mode_cycle()
{
    // Clock and title, clock only (center), analog, title only, nothing, and around again.
    DisplayMode m = {true, true};
    m = next_display_mode(m);
    CHECK(m.show_clock && !m.show_title && !m.analog, "clock and title goes to the center clock");
    m = next_display_mode(m);
    CHECK(m.show_clock && !m.show_title && m.analog, "the center clock goes to the analog clock");
    m = next_display_mode(m);
    CHECK(!m.show_clock && m.show_title && !m.analog, "the analog clock goes to title only");
    m = next_display_mode(m);
    CHECK(!m.show_clock && !m.show_title && !m.analog, "title only goes to nothing");
    m = next_display_mode(m);
    CHECK(m.show_clock && m.show_title && !m.analog, "nothing goes back to clock and title");
    // A saved analog value counts only in the analog mode.
    CHECK(analog_mode(true, false, true) && !analog_mode(true, true, true) && !analog_mode(false, false, true) &&
          !analog_mode(true, false, false), "analog_mode");
    // Aerials: the analog clock alone, no title.
    Layout l = layout_for(true, false, true);
    CHECK(l.clock == ClockPlacement::ANALOG && !l.title, "analog layout");
    l = layout_for(true, true, true);
    CHECK(l.clock == ClockPlacement::CORNER && l.title, "a title turns the analog clock into the corner clock");
    // Album Clock: the analog clock alone, no center clock, no date title.
    using esp_brookesia::apps::photos::Visible;
    Visible v = esp_brookesia::apps::photos::visible_for(true, false, true, true, true);
    CHECK(v.analog_clock && !v.center_clock && !v.corner_clock && !v.title, "Album Clock analog: %d %d %d %d",
          v.analog_clock, v.center_clock, v.corner_clock, v.title);
    v = esp_brookesia::apps::photos::visible_for(true, false, false, true, true);
    CHECK(!v.analog_clock, "the analog clock shows before the time is set");
    v = esp_brookesia::apps::photos::visible_for(true, false, true, true, false);
    CHECK(v.center_clock && !v.analog_clock, "the center clock mode shows the analog clock");
    // Both apps step through it, save it under "analog" and draw it from the shared header.
    const char *apps[] = {
        "../../components/brookesia_app_aerials/esp_brookesia_app_aerials.cpp",
        "../../components/brookesia_app_photos/esp_brookesia_app_photos.cpp",
    };
    for (const char *path : apps) {
        std::string src = read_file(path);
        CHECK(!src.empty(), "could not read %s", path);
        CHECK(src.find("#include \"aerials_analog.hpp\"") != std::string::npos, "%s does not read aerials_analog.hpp", path);
        CHECK(src.find("next_display_mode({s.show_clock, s.show_title, s.analog})") != std::string::npos,
              "%s steps the mode without the analog step", path);
        CHECK(src.find("NVS_KEY_ANALOG = \"analog\"") != std::string::npos &&
              src.find("settings_save_u8_later(NVS_NAMESPACE, NVS_KEY_ANALOG") != std::string::npos,
              "%s does not save the analog mode", path);
        CHECK(src.find("analog_shape_coverage(") != std::string::npos && src.find("analog_marks(") != std::string::npos &&
              src.find("analog_mark_coverage(") != std::string::npos && src.find("analog_finish") != std::string::npos,
              "%s draws the analog clock another way", path);
        CHECK(src.find("analog_seconds_bands(") != std::string::npos && src.find("analog_seconds_planes(") != std::string::npos &&
              src.find("t.tm_sec") != std::string::npos, "%s does not draw the seconds hand", path);
        CHECK(src.find("analog_px(") == std::string::npos, "%s keeps analog sizes of its own", path);
    }
    printf("ok   the middle key: clock and title, center clock, analog clock, title only, nothing, in both apps\n");
}

static void test_marks_reserve()
{
    AnalogMarksMost most = analog_marks_most(lookup, &s_marks);
    CHECK(most.pictures == ANALOG_MARKS_MOST_PICTURES, "the marks have at most %d pictures a minute, not %d: update "
          "ANALOG_MARKS_MOST_PICTURES", most.pictures, ANALOG_MARKS_MOST_PICTURES);
    CHECK(most.pixel_bytes == ANALOG_MARKS_MOST_PIXEL_BYTES, "the marks' pictures take at most %zu bytes a minute, not "
          "%zu: update ANALOG_MARKS_MOST_PIXEL_BYTES", most.pixel_bytes, ANALOG_MARKS_MOST_PIXEL_BYTES);
    const size_t headers[] = {28, sizeof(video::OverlayImage)};
    for (size_t header : headers) {
        size_t real = analog_marks_max_bytes(lookup, header, [](const AnalogBox & b) {
            return video::overlay_block_bytes(b.w, b.h);
        }, &s_marks);
        size_t reserve = analog_marks_reserve_bytes(header);
        CHECK(reserve >= real, "%zu byte headers: the reserve (%zu) is smaller than the largest minute's marks (%zu)",
              header, reserve, real);
        CHECK(reserve - real <= 256, "%zu byte headers: the reserve (%zu) is %zu bytes over the largest minute's marks",
              header, reserve, reserve - real);
    }
    std::string src = read_file("../../components/brookesia_app_aerials/esp_brookesia_app_aerials.cpp");
    CHECK(src.find("analog_marks_max_bytes(") == std::string::npos, "Aerials scans all 720 minutes for the marks' "
          "reserve when the analog mode first shows");
    CHECK(src.find("analog_marks_reserve_bytes(sizeof(video::OverlayImage))") != std::string::npos,
          "Aerials does not reserve the marks from the pinned sizes");
    printf("ok   the marks' reserve from pinned sizes: at most %d pictures, %zu pixel bytes, no scan at mode entry\n",
           most.pictures, most.pixel_bytes);
}

// The first analog draw after an app opens or the mode key shows it takes only that minute's layout: every size
// it needs (the marks slot, the hands' block and halves, whether the lent slots fit) is pinned, so neither app
// lays out all 720 minutes first. That scan made Album Clock's analog clock show seconds late the first time.
// The pinned sizes are compile time constants (a scan could not be), checked here against the scans.
static void test_first_show_no_scan()
{
    namespace ph = esp_brookesia::apps::photos;
    static_assert(ph::analog_marks_slot_bytes(28) > 0 && ph::analog_marks_slot_bytes(40) > 0,
                  "Album Clock's marks slot size is not known without a scan");
    static_assert(analog_shape_reserve_bytes() > 0, "Aerials' hands block is not known without a scan");
    static_assert(ph::analog_fits(4, 128 * 1024, ph::analog_marks_slot_bytes(40), 16 * 1024),
                  "whether the analog clock fits the lent slots is not known without a scan");
    CHECK(analog_shape_max_pixels() == ANALOG_SHAPE_MOST_PIXELS, "the hands' largest box has %zu pixels, not %zu: "
          "update ANALOG_SHAPE_MOST_PIXELS", analog_shape_max_pixels(), ANALOG_SHAPE_MOST_PIXELS);
    CHECK(analog_shape_max_h() == ANALOG_SHAPE_MOST_H, "the hands' tallest box is %d rows, not %d: update "
          "ANALOG_SHAPE_MOST_H", analog_shape_max_h(), ANALOG_SHAPE_MOST_H);
    CHECK(ph::analog_piece_max_bytes() == ph::ANALOG_PIECE_MOST_BYTES, "the hands' largest half takes %zu bytes, not "
          "%zu: update ANALOG_PIECE_MOST_BYTES", ph::analog_piece_max_bytes(), ph::ANALOG_PIECE_MOST_BYTES);
    CHECK(analog_shape_reserve_bytes() == 3 * analog_shape_max_pixels() + 4 * (size_t)analog_shape_max_h(),
          "Aerials' hands block is not the largest hands picture's");
    // Album Clock's marks slot from the pinned sizes holds every minute's marks, as the scan found them.
    const size_t headers[] = {28, 40};
    for (size_t header : headers) {
        size_t real = ph::ANALOG_MARKS_HEADERS_AT + analog_marks_max_bytes(lookup, header, analog_picture_bytes,
                      &s_marks);
        size_t slot = ph::analog_marks_slot_bytes(header);
        CHECK(slot >= real, "%zu byte headers: Album Clock's marks slot (%zu) is smaller than the largest minute's "
              "marks (%zu)", header, slot, real);
        CHECK(ph::analog_seconds_at(slot) + ph::analog_seconds_slot_bytes(header) <= 128 * 1024,
              "%zu byte headers: the marks and the seconds do not fit one 128 KB slot", header);
    }
    // No scan is left on either app's path to the first analog frame.
    struct Src {
        const char *path;
        const char *scans[4];
    };
    const Src srcs[] = {
        {"../../components/brookesia_app_photos/esp_brookesia_app_photos.cpp",
         {"analog_marks_max_bytes(", "analog_shape_max_pixels(", "analog_shape_max_h(", "analog_piece_max_bytes("}},
        {"../../components/brookesia_app_aerials/esp_brookesia_app_aerials.cpp",
         {"analog_marks_max_bytes(", "analog_shape_max_pixels(", "analog_shape_max_h(", "analog_marks_most("}},
    };
    for (const Src &sr : srcs) {
        std::string src = read_file(sr.path);
        for (const char *scan : sr.scans) {
            CHECK(src.find(scan) == std::string::npos, "%s calls %s...), a scan of all 720 minutes", sr.path, scan);
        }
    }
    std::string app = read_file("../../components/brookesia_app_photos/esp_brookesia_app_photos.cpp");
    CHECK(app.find("analog_marks_slot_bytes(sizeof(lv_image_dsc_t))") != std::string::npos &&
          app.find("analog_marks_slot_bytes(aerials::analog_glyph") == std::string::npos,
          "Album Clock does not take its marks slot from the pinned sizes");
    std::string album = read_file("../../components/brookesia_app_photos/photos_analog.hpp");
    size_t fits = album.find("constexpr bool analog_fits(");
    size_t marks = album.find("constexpr size_t analog_marks_slot_bytes(");
    CHECK(fits != std::string::npos && marks != std::string::npos, "Album Clock's analog_fits or marks slot size is "
          "worked out at run time");
    CHECK(album.find("analog_marks_max_bytes(") == std::string::npos, "Album Clock's helpers scan the marks");
    printf("ok   the first analog draw needs no scan: marks slot %zu (28 byte headers) and %zu (40), hands block %zu, "
           "half %zu, all pinned and checked against every minute\n", ph::analog_marks_slot_bytes(28),
           ph::analog_marks_slot_bytes(40), analog_shape_reserve_bytes(), ph::ANALOG_PIECE_MOST_BYTES);
}

static const int64_t T0 = 1764700000LL * SECOND_US;

static void test_seconds_schedule()
{
    SecondsSchedule sc;
    SecondsStep st = sc.step(T0 + 400000);
    CHECK(st.draw && st.second == T0 / SECOND_US, "entering the mode 0.4 s into a second does not draw the hand at once");
    CHECK(st.wake_us == T0 + SECOND_US + SECONDS_WAKE_AFTER_US, "after the entry draw it wakes at %lld, not just "
          "after the next second", (long long)(st.wake_us - T0));
    st = sc.step(T0 + 600000);
    CHECK(!st.draw && st.wake_us == T0 + SECOND_US + SECONDS_WAKE_AFTER_US, "a second wake in the same second draws");
    sc.restart();
    st = sc.step(T0 + 700000);
    CHECK(st.draw && st.second == T0 / SECOND_US, "new hands in the same second do not redraw the seconds hand");
    st = sc.step(T0 + SECOND_US - 1000);
    CHECK(!st.draw && st.wake_us == T0 + SECOND_US + SECONDS_WAKE_AFTER_US, "an early wake draws the old second");

    SecondsSchedule run;
    uint32_t seed = 12345;
    int64_t now = T0 + 777000;
    run.restart();
    st = run.step(now);
    int64_t last = st.second;
    int missed = 0;
    int twice = 0;
    int64_t latest = 0;
    for (int i = 0; i < 600; i++) {
        seed = seed * 1103515245u + 12345u;
        now = st.wake_us + (int64_t)((seed >> 8) % 40000);
        st = run.step(now);
        if (!st.draw) {
            twice++;
            continue;
        }
        missed += (st.second != last + 1) ? 1 : 0;
        latest = std::max(latest, now - st.second * SECOND_US);
        last = st.second;
    }
    CHECK(missed == 0, "%d seconds were skipped", missed);
    CHECK(twice == 0, "%d wakes drew nothing", twice);
    CHECK(latest <= SECONDS_WAKE_AFTER_US + 40000, "a second was drawn %lld ms after it began",
          (long long)(latest / 1000));
    int64_t late = st.wake_us + 3300000;
    SecondsStep lst = run.step(late);
    CHECK(lst.draw && lst.second == late / SECOND_US, "a late wake draws second %lld, not the current %lld",
          (long long)(lst.second - T0 / SECOND_US), (long long)(late / SECOND_US - T0 / SECOND_US));
    CHECK(lst.wake_us == (late / SECOND_US + 1) * SECOND_US + SECONDS_WAKE_AFTER_US, "after a late wake it does not "
          "wake for the next second");
    SecondsStep back = run.step(late - 1500000);
    CHECK(back.draw && back.second == (late - 1500000) / SECOND_US, "the clock set back leaves the hand ahead");

    std::string src = read_file("../../components/brookesia_app_aerials/esp_brookesia_app_aerials.cpp");
    std::string player = read_file("../../components/brookesia_app_video/video_player.cpp");
    CHECK(src.find("SecondsSchedule schedule;") != std::string::npos && src.find("int64_t wake = wall_us();") != std::string::npos &&
          src.find("schedule.step(wake)") != std::string::npos,
          "Aerials does not time the seconds hand by the wall clock's seconds");
    CHECK(src.find("xTaskCreatePinnedToCoreWithCaps(seconds_task") != std::string::npos,
          "the seconds hand is not drawn on a task of its own");
    CHECK(src.find("constexpr UBaseType_t SECONDS_PRIORITY = 4;") != std::string::npos &&
          player.find("&p->dec_args[i], 3, i,") != std::string::npos,
          "the seconds hand's task does not run above the video decoders");
    CHECK(src.find("(s_sec.task == nullptr) && (t.tm_sec != s.clock_second)") != std::string::npos,
          "the LVGL tick still draws the seconds hand while its task runs");
    size_t show = src.find("seconds_show(t.tm_hour, t.tm_min);");
    size_t hands = src.find("ok = draw_analog_hands(scratch, f) && ok;");
    CHECK(show != std::string::npos && hands != std::string::npos && show > hands,
          "the mode entry does not start the seconds hand once the hands are drawn");
    printf("ok   the seconds hand: drawn at once on mode entry, then every second within 42 ms of its start, no "
           "second skipped, a late wake draws the current second, on its own task above the decoders\n");
}

int main()
{
    test_sizes();
    test_ring();
    test_time_and_hands();
    test_numbers();
    test_mark_pictures();
    test_mark_fade();
    test_hand_shapes();
    test_one_shadow();
    test_boxes_and_memory();
    test_marks_reserve();
    test_first_show_no_scan();
    test_seconds_schedule();
    test_mode_cycle();
    if (s_failures != 0) {
        printf("%d analog clock check(s) failed\n", s_failures);
        return 1;
    }
    return 0;
}
