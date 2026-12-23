// The pin mode of Aerials and the Timer: a tap toggles it, next and previous keep it and the video showing is saved
// (pinned or not), a restart opens on that video with the same state, no automatic advance while pinned, a missing file opens as usual (still
// pinned), when the icon shows, where it sits (inside the glass's corner, clear of the Timer's ring and controls and of Aerials' clocks and caption) and how it
// is drawn (outlined or filled, the controls' 3 px stroke).
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>
#include "aerials_layout.hpp"
#include "aerials_shuffle.hpp"
#include "pin_icon.hpp"
#include "timer_draw.hpp"
#include "timer_layout.hpp"
#include "timer_logic.hpp"
#include "timer_redraw.hpp"
#include "video_pin.hpp"

namespace aerials = esp_brookesia::apps::aerials;
namespace timer = esp_brookesia::apps::timer;
using aerials::PinReveal;
using aerials::PinTap;
using aerials::VideoPin;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const std::vector<std::string> NAMES = {"a.mjpeg", "b.mjpeg", "c.mjpeg", "d.mjpeg", "e.mjpeg"};

static int load(VideoPin &pin, bool pinned, const char *saved, const std::vector<std::string> &names = NAMES)
{
    return pin.load(pinned, saved, (int)names.size(), [&](int i) {
        return names[(size_t)i].c_str();
    });
}

// What the app does: counts the writes to flash. A video start saves the name only when it changed; a tap
// saves the flag.
static std::string s_saved_name;
static int s_name_writes = 0;
static void show(VideoPin &pin, int index)
{
    if (pin.shown(index, NAMES[(size_t)index].c_str())) {
        s_saved_name = NAMES[(size_t)index];
        s_name_writes++;
    }
}

static void test_tap_toggles_mode()
{
    VideoPin pin;
    CHECK(load(pin, false, "") == -1 && !pin.pinned() && !pin.forgot(), "nothing saved: not pinned");
    show(pin, 2);
    CHECK(pin.tap(2) == PinTap::PINNED && pin.pinned(), "a tap pins the app");
    // The icon is filled whatever video shows: pinned() does not depend on the video.
    show(pin, 4);
    CHECK(pin.pinned(), "next to e: the app is still pinned, the icon stays filled");
    show(pin, 0);
    CHECK(pin.pinned(), "previous to a: still pinned");
    CHECK(pin.tap(0) == PinTap::UNPINNED && !pin.pinned(), "a tap unpins the app");
    CHECK(strcmp(pin.name(), "a.mjpeg") == 0, "unpinning keeps the video as the last shown");
    CHECK(pin.tap(3) == PinTap::PINNED && pin.pinned(), "a tap pins again, on any video");
    CHECK(pin.tap(3) == PinTap::UNPINNED, "and unpins: it is a mode, not one video's");
    CHECK(pin.tap(-1) == PinTap::NONE && !pin.pinned(), "no video playing: a tap does nothing");
    printf("ok   a tap toggles the pinned mode; the pinned mode does not belong to one video\n");
}

static void test_last_video_saved_only_on_change()
{
    VideoPin pin;
    load(pin, false, "");
    s_name_writes = 0;
    s_saved_name.clear();
    show(pin, 1);
    CHECK(s_saved_name == "b.mjpeg" && s_name_writes == 1, "not pinned: the video showing is saved too");
    show(pin, 1);
    CHECK(s_name_writes == 1, "the same video again: no write");
    show(pin, 3);
    CHECK(s_saved_name == "d.mjpeg" && s_name_writes == 2 && !pin.pinned(), "not pinned, next to d: d is saved");
    pin.tap(3);
    show(pin, 3);
    CHECK(s_name_writes == 2, "pinning on the video already saved writes no name");
    show(pin, 1);
    CHECK(pin.pinned() && s_saved_name == "b.mjpeg" && s_name_writes == 3, "pinned, previous to b: still pinned, b is saved");
    std::string long_name(aerials::PIN_NAME_MAX, 'x');
    CHECK(!pin.shown(2, long_name.c_str()) && strcmp(pin.name(), "b.mjpeg") == 0, "a name too long to keep is not saved");
    printf("ok   the video showing is saved whenever it changes, pinned or not, and only then\n");
}

static void test_restart()
{
    VideoPin pin;
    // Restart on d, pinned: opens on d, pinned.
    CHECK(load(pin, true, "d.mjpeg") == 3 && pin.pinned() && pin.index() == 3 && !pin.forgot(),
          "pinned and on d at restart: opens on d, pinned");
    // Restart on d, not pinned: opens on d too, not pinned.
    CHECK(load(pin, false, "d.mjpeg") == 3 && !pin.pinned() && pin.index() == 3,
          "not pinned and on d at restart: opens on d, not pinned");
    // The file is gone, or no name was saved: opens as usual with the saved pinned state.
    CHECK(load(pin, true, "gone.mjpeg") == -1 && pin.pinned() && pin.forgot(), "pinned, file gone: as usual, still pinned");
    CHECK(load(pin, false, "gone.mjpeg") == -1 && !pin.pinned() && pin.forgot(), "not pinned, file gone: as usual, not pinned");
    CHECK(load(pin, true, "") == -1 && pin.pinned() && !pin.forgot(), "pinned, no file saved: as usual, still pinned");
    CHECK(load(pin, false, "D.MJPEG") == -1 && !pin.pinned(), "names compare exactly, as the app saved them");
    s_name_writes = 0;
    load(pin, true, "gone.mjpeg");
    show(pin, 2);
    CHECK(pin.pinned() && s_saved_name == "c.mjpeg" && s_name_writes == 1, "then the video that opened is saved");
    load(pin, true, "c.mjpeg");
    s_name_writes = 0;
    show(pin, 2);
    CHECK(s_name_writes == 0, "opening on the saved video writes nothing");
    std::vector<std::string> fewer = {"b.mjpeg", "d.mjpeg"};
    CHECK(load(pin, false, "d.mjpeg", fewer) == 1, "the saved video is found when other videos are gone");

    // Opening on the saved video: the order starts with it, and the rest of the round is the others.
    for (uint32_t seed = 1; seed < 40; seed++) {
        aerials::ShuffleOrder order(seed);
        order.reset(NAMES.size());
        order.start_with(3);
        CHECK(order.current() == 3, "seed %u: the saved video plays first", (unsigned)seed);
        std::set<int> rest;
        for (size_t i = 1; i < NAMES.size(); i++) {
            int v = order.next();
            CHECK(v != 3, "seed %u: that video does not come again in its round", (unsigned)seed);
            rest.insert(v);
        }
        CHECK(rest.size() == NAMES.size() - 1, "seed %u: next walks every other video once", (unsigned)seed);
        for (size_t i = 1; i < NAMES.size(); i++) {
            order.prev();
        }
        CHECK(order.current() == 3 && order.prev() == 3, "seed %u: previous comes back to it and stays",
              (unsigned)seed);
    }
    aerials::ShuffleOrder one(7);
    one.reset(1);
    one.start_with(0);
    CHECK(one.current() == 0 && one.next() == 0, "one video: it plays again");
    aerials::ShuffleOrder bad(7);
    bad.reset(3);
    bad.start_with(5);
    CHECK(bad.current() == -1, "a start past the list starts nothing");
    printf("ok   a restart opens on the last video shown with the same pinned state; a missing file opens as usual\n");
}

static void test_no_auto_advance()
{
    VideoPin pin;
    int nexts = 0;
    auto next = [&]() {
        nexts++;
        return 9;
    };
    load(pin, false, "");
    CHECK(aerials::video_after_end(pin, 2, false, next) == 9 && nexts == 1, "not pinned: the next video, as before");
    pin.tap(2);
    nexts = 0;
    CHECK(aerials::video_after_end(pin, 2, false, next) == 2 && nexts == 0, "pinned on c, c ended: c plays again");
    show(pin, 4);
    CHECK(aerials::video_after_end(pin, 4, false, next) == 4 && nexts == 0,
          "pinned, browsed to e: e plays again, the order does not move");
    CHECK(aerials::video_after_end(pin, 2, true, next) == 9 && nexts == 1, "the video did not open: the next one");
    CHECK(aerials::video_after_end(pin, -1, false, next) == 9, "nothing played yet: the next one");
    pin.tap(4);
    nexts = 0;
    CHECK(aerials::video_after_end(pin, 4, false, next) == 9 && nexts == 1, "unpinned: it moves on again");
    load(pin, true, "gone.mjpeg");
    nexts = 0;
    CHECK(aerials::video_after_end(pin, 1, false, next) == 1 && nexts == 0, "pinned with its file gone: still no advance");
    printf("ok   pinned, a video that ends plays again, on any video; not pinned, the next video plays\n");
}

static void test_reveal()
{
    CHECK(aerials::CONTROLS_SHOW_MS == timer::ICONS_SHOW_MS, "Aerials' pin hides after the Timer controls' delay");
    CHECK(aerials::PIN_TAP_SLOP == timer::TAP_SLOP, "the same tap slop as the Timer");
    PinReveal r;
    CHECK(!r.shown(0) && !r.shown(100000), "hidden until a tap");
    r.press(1000);
    CHECK(!r.tap(true, 1100), "a tap on the hidden pin only shows it");
    CHECK(r.shown(1100) && r.shown(1100 + aerials::CONTROLS_SHOW_MS - 1) && !r.shown(1100 + aerials::CONTROLS_SHOW_MS),
          "it shows for CONTROLS_SHOW_MS after the tap");
    r.press(2000);
    CHECK(r.tap(true, 2100), "a tap on the showing pin acts");
    CHECK(r.shown(2100 + aerials::CONTROLS_SHOW_MS - 1), "and keeps it showing for the full delay");
    r.press(3000);
    CHECK(!r.tap(false, 3050) && r.shown(3050 + 2000), "a tap elsewhere keeps it showing and does nothing");
    r.press(3000 + 50 + aerials::CONTROLS_SHOW_MS);
    CHECK(!r.tap(true, 3100 + aerials::CONTROLS_SHOW_MS), "the pin had hidden when the finger went down: no act");
    PinReveal sw;
    sw.press(0);
    sw.swipe();
    CHECK(!sw.shown(10), "a swipe does not show the pin");
    r.hide();
    CHECK(!r.shown(3200 + aerials::CONTROLS_SHOW_MS), "hide() hides it");
    CHECK(aerials::is_plain_tap(40, -40) && !aerials::is_plain_tap(41, 0) && !aerials::is_plain_tap(0, -41),
          "a plain tap moves at most 40 px");

    // The Timer: the pin is a control like the others, acting only when the controls were showing.
    timer::TimerModel model(10);
    timer::ButtonPanel panel;
    panel.touch_down(100000);
    CHECK(timer::tap_input(model, panel, timer::Button::PIN, 100050) == timer::Button::NONE,
          "Timer: a tap on the hidden pin only shows the controls");
    panel.touch_down(100500);
    CHECK(timer::tap_input(model, panel, timer::Button::PIN, 100550) == timer::Button::PIN &&
          model.state() == timer::TimerState::SET && model.full_minutes() == 10,
          "Timer: a tap on the showing pin reaches the app and leaves the timer alone");
    printf("ok   the pin shows on a tap for the controls' delay; a tap on it acts only while it shows\n");
}

// The panel's visible edge in the top left corner (from test_timer.cpp): for rows 0, 4, 8, ... the first
// visible x.
static const float VISIBLE_X[] = {95.4f, 53.5f, 42.4f, 34.8f, 28.8f, 23.9f, 19.8f, 16.5f, 13.6f, 11.1f, 9.1f, 7.3f,
                                  5.8f, 4.5f, 3.4f, 2.5f, 1.8f, 1.2f, 0.8f, 0.5f, 0.2f, 0.1f, 0.0f, 0.0f};

static float visible_from(int row)
{
    int i = row / 4;
    int n = (int)(sizeof(VISIBLE_X) / sizeof(VISIBLE_X[0]));
    return (i < n) ? VISIBLE_X[i] : 0.0f;
}

struct Icon {
    std::vector<int> gray;
    std::vector<int> alpha;
    int a(int c, int r) const
    {
        return alpha[(size_t)r * aerials::PIN_PIC + c];
    }
    int g(int c, int r) const
    {
        return gray[(size_t)r * aerials::PIN_PIC + c];
    }
    bool line(int c, int r) const  // the white stroke, not its shadow
    {
        return (a(c, r) > 60) && (g(c, r) > 128);
    }
};

static Icon draw_icon(bool filled)
{
    Icon ic;
    ic.gray.assign(aerials::PIN_PIC * aerials::PIN_PIC, 0);
    ic.alpha.assign(aerials::PIN_PIC * aerials::PIN_PIC, 0);
    aerials::draw_pin_icon(filled, [&](int c, int r, int g, int a) {
        ic.gray[(size_t)r * aerials::PIN_PIC + c] = g;
        ic.alpha[(size_t)r * aerials::PIN_PIC + c] = a;
    });
    return ic;
}

static const int PIN_ALPHA_MAX = 153;  // 60% of 255

static void test_icon()
{
    Icon out = draw_icon(false);
    Icon fill = draw_icon(true);
    for (const Icon *ic : {&out, &fill}) {
        int line_max = 0;
        int shadow_max = 0;
        for (int r = 0; r < aerials::PIN_PIC; r++) {
            for (int c = 0; c < aerials::PIN_PIC; c++) {
                line_max = std::max(line_max, ic->a(c, r));
                if (ic->g(c, r) <= 10) {
                    shadow_max = std::max(shadow_max, ic->a(c, r));
                }
            }
        }
        CHECK(line_max == PIN_ALPHA_MAX, "the icon is 60%% opaque (153 of 255), got %d", line_max);
        CHECK(shadow_max <= (int)(0.45f * PIN_ALPHA_MAX + 1.0f), "the shadow is scaled the same way, got %d", shadow_max);
    }
    int mid = aerials::PIN_PIC / 2;
    // The body's middle, on the 24 px grid at (12, 7): open in the outline, white when filled.
    aerials::PinPoint body = aerials::pin_px({12.0f, 7.0f});
    CHECK(out.a((int)body.x, (int)body.y) == 0 || !out.line((int)body.x, (int)body.y), "outline: the body is open");
    CHECK(fill.line((int)body.x, (int)body.y) && fill.a((int)body.x, (int)body.y) == PIN_ALPHA_MAX, "filled: the body is white at 60%%");
    // The needle: a 3 px stroke, as the Timer's controls.
    aerials::PinPoint needle = aerials::pin_px({12.0f, 18.0f});
    int row = (int)needle.y;
    int run = 0;
    for (int c = 0; c < aerials::PIN_PIC; c++) {
        if (out.a(c, row) >= 100 && out.g(c, row) > 200) {
            run++;
        }
    }
    CHECK(run == 3, "the needle is a 3 px stroke, %d px", run);
    CHECK(aerials::PIN_STROKE == timer::BTN_STROKE, "the controls' stroke weight");
    // The outline's head stroke is as wide as the needle.
    int head_row = -1;
    for (int r = 0; r < mid; r++) {
        if (out.line(mid, r)) {
            head_row = r;
            break;
        }
    }
    int thick = 0;
    for (int r = head_row; (r >= 0) && (r < aerials::PIN_PIC) && out.line(mid, r); r++) {
        thick++;
    }
    CHECK(thick >= 3 && thick <= 4, "the head's top stroke is about 3 px, %d", thick);
    // The whole icon, shadow included, stays inside its picture, and the shadow falls below.
    int top = aerials::PIN_PIC;
    int bottom = -1;
    for (int r = 0; r < aerials::PIN_PIC; r++) {
        for (int c = 0; c < aerials::PIN_PIC; c++) {
            if (fill.line(c, r)) {
                top = std::min(top, r);
                bottom = std::max(bottom, r);
            }
        }
        CHECK(out.a(0, r) == 0 && out.a(aerials::PIN_PIC - 1, r) == 0 && fill.a(0, r) == 0 &&
              fill.a(aerials::PIN_PIC - 1, r) == 0, "row %d: nothing at the picture's sides", r);
    }
    CHECK(bottom - top + 1 >= 26 && bottom - top + 1 <= 32, "the pin is %d px tall, about the play icon's 30",
          bottom - top + 1);
    CHECK(fill.a(mid, aerials::PIN_PIC - 1) == 0 && fill.a(mid, 0) == 0, "nothing at the picture's top and bottom");
    // The overlay format: the same pixels, alpha scaled to 0..32, and spans.
    std::vector<uint16_t> color(aerials::PIN_PIC * aerials::PIN_PIC);
    std::vector<uint8_t> alpha(aerials::PIN_PIC * aerials::PIN_PIC);
    std::vector<uint16_t> span(aerials::PIN_PIC * 2);
    aerials::draw_pin_overlay(true, color.data(), alpha.data(), span.data(), 32);
    bool same = true;
    for (int r = 0; r < aerials::PIN_PIC; r++) {
        for (int c = 0; c < aerials::PIN_PIC; c++) {
            int want = (fill.a(c, r) * 32 + 127) / 255;
            same = same && (alpha[(size_t)r * aerials::PIN_PIC + c] == want);
            if ((alpha[(size_t)r * aerials::PIN_PIC + c] != 0) && ((c < span[2 * r]) || (c >= span[2 * r + 1]))) {
                same = false;
            }
        }
    }
    CHECK(same, "the overlay copy has the same alpha and spans that hold it");
    printf("ok   the pin icon: outlined or filled, a 3 px stroke with a shadow, about 30 px tall\n");
}

// Every white pixel of the icon at (cx, cy) on the screen is inside the glass's corner and 32 px from the top.
static void check_icon_visible(const char *app, int cx, int cy)
{
    int x0 = cx - aerials::PIN_PIC / 2;
    int y0 = cy - aerials::PIN_PIC / 2;
    for (bool filled : {false, true}) {
        Icon ic = draw_icon(filled);
        for (int r = 0; r < aerials::PIN_PIC; r++) {
            for (int c = 0; c < aerials::PIN_PIC; c++) {
                if (!ic.line(c, r)) {
                    continue;
                }
                int sx = x0 + c;
                int sy = y0 + r;
                CHECK(sy >= 32 && sx >= 14, "%s: pin pixel (%d, %d) within 32 px of the top or 14 px of the side", app,
                      sx, sy);
                CHECK(sx + 0.5f >= visible_from(sy) + 8.0f, "%s: pin pixel (%d, %d) too close to the round corner", app,
                      sx, sy);
            }
        }
    }
}

static bool overlaps(int ax0, int ax1, int ay0, int ay1, int bx0, int bx1, int by0, int by1)
{
    return (ax0 < bx1) && (bx0 < ax1) && (ay0 < by1) && (by0 < ay1);
}

static void test_timer_place()
{
    check_icon_visible("Timer", timer::PIN_CX, timer::PIN_CY);
    // The pin's target holds the icon and nothing of the controls row; the row's targets stay as they were.
    timer::HitZone pz = timer::pin_zone();
    CHECK(timer::button_at(timer::PIN_CX, timer::PIN_CY) == timer::Button::PIN, "a tap on the icon hits the pin");
    CHECK(timer::button_at(0, 0) == timer::Button::PIN && timer::button_at(pz.x1 - 1, pz.y1 - 1) == timer::Button::PIN,
          "the target reaches the corner");
    CHECK(timer::button_at(pz.x1, timer::PIN_CY) == timer::Button::NONE &&
          timer::button_at(timer::PIN_CX, pz.y1) == timer::Button::NONE, "right of and below the target: nothing");
    CHECK(pz.x1 - timer::PIN_CX >= 35 && pz.y1 - timer::PIN_CY >= 35, "a finger sized target");
    for (timer::Button b : timer::ROW_BUTTONS) {
        timer::HitZone z = timer::button_zone(b);
        CHECK(!overlaps(pz.x0, pz.x1, pz.y0, pz.y1, z.x0, z.x1, z.y0, z.y1), "the pin's target overlaps button %d", (int)b);
        int cx = timer::button_center_x(b);
        CHECK(timer::button_at(cx, timer::BTN_CENTER_Y) == b, "button %d still hits itself", (int)b);
    }
    CHECK(!overlaps(timer::PIN_PIC_X, timer::PIN_PIC_X + aerials::PIN_PIC, timer::PIN_PIC_Y,
                    timer::PIN_PIC_Y + aerials::PIN_PIC, timer::DIGITS_X, timer::DIGITS_X + timer::DIGITS_W,
                    timer::DIGITS_Y, timer::DIGITS_Y + timer::DIGITS_H), "the pin's picture clear of the digits");
    // The ring, normal and ringing (without its glow, which may fade under the pin's shadow), never touches the
    // pin's white stroke.
    for (bool ringing : {false, true}) {
        timer::RingStyle st = ringing ? timer::ring_style_ringing() : timer::ring_style_normal();
        st.glow_px = 0;
        std::vector<uint16_t> color(aerials::PIN_PIC * aerials::PIN_PIC);
        std::vector<uint8_t> alpha(aerials::PIN_PIC * aerials::PIN_PIC);
        timer::Canvas cv;
        cv.x = timer::PIN_PIC_X;
        cv.y = timer::PIN_PIC_Y;
        cv.w = aerials::PIN_PIC;
        cv.h = aerials::PIN_PIC;
        cv.color = color.data();
        cv.alpha = alpha.data();
        cv.clear();
        timer::draw_ring(cv, timer::RingGeometry{}, st, 1.0f);
        int ring_px = 0;
        for (uint8_t a : alpha) {
            ring_px += (a > 0) ? 1 : 0;
        }
        CHECK(ring_px > 0, "the ring passes through the pin's picture (the test looks at the right place)");
        int min_gap = 1000;
        for (bool filled : {false, true}) {
            Icon ic = draw_icon(filled);
            for (int r = 0; r < aerials::PIN_PIC; r++) {
                for (int c = 0; c < aerials::PIN_PIC; c++) {
                    if (!ic.line(c, r)) {
                        continue;
                    }
                    for (int rr = 0; rr < aerials::PIN_PIC; rr++) {
                        for (int cc = 0; cc < aerials::PIN_PIC; cc++) {
                            if (alpha[(size_t)rr * aerials::PIN_PIC + cc] > 0) {
                                int gap = std::max(std::abs(rr - r), std::abs(cc - c));
                                min_gap = std::min(min_gap, gap);
                            }
                        }
                    }
                }
            }
        }
        CHECK(min_gap >= 4, "%s ring: at least 4 px between the ring and the pin, %d", ringing ? "the ringing" : "the",
              min_gap);
    }
    printf("ok   Timer: the pin sits in the top left corner inside the ring and the glass, its target apart from "
           "the controls row\n");
}

static void test_aerials_place()
{
    check_icon_visible("Aerials", aerials::PIN_CX, aerials::PIN_CY);
    int px0 = aerials::PIN_CX - aerials::PIN_PIC / 2;
    int py0 = aerials::PIN_CY - aerials::PIN_PIC / 2;
    int px1 = px0 + aerials::PIN_PIC;
    int py1 = py0 + aerials::PIN_PIC;
    aerials::PinZone z = aerials::pin_zone();
    const int S = aerials::LAYOUT_SCREEN;
    struct Box {
        const char *name;
        int x0, x1, y0, y1;
    };
    // Every picture any display mode shows: clock and title, clock only (center), title only, nothing.
    const Box boxes[] = {
        {"the corner clock", S - aerials::CLOCK_W, S, 0, aerials::CLOCK_H},
        {"the caption", 0, S, S - aerials::CAPTION_H, S},
        {"the center clock", aerials::CENTER_X, aerials::CENTER_X + aerials::CENTER_W, aerials::CENTER_Y,
         aerials::CENTER_Y + aerials::CENTER_H},
    };
    for (const Box &b : boxes) {
        CHECK(!overlaps(px0, px1, py0, py1, b.x0, b.x1, b.y0, b.y1), "the pin's picture overlaps %s", b.name);
        CHECK(!overlaps(z.x0, z.x1, z.y0, z.y1, b.x0, b.x1, b.y0, b.y1), "the pin's target overlaps %s", b.name);
    }
    CHECK(aerials::on_pin(aerials::PIN_CX, aerials::PIN_CY) && aerials::on_pin(0, 0) &&
          aerials::on_pin(z.x1 - 1, z.y1 - 1), "a tap on the icon or toward the corner hits the pin");
    CHECK(!aerials::on_pin(z.x1, aerials::PIN_CY) && !aerials::on_pin(aerials::PIN_CX, z.y1) &&
          !aerials::on_pin(240, 240), "right of, below and away from the target: nothing");
    CHECK(aerials::PIN_CX == timer::PIN_CX && aerials::PIN_CY == timer::PIN_CY,
          "the pin sits at the same place in both apps");
    printf("ok   Aerials: the pin sits in the top left corner, clear of both clocks and the caption\n");
}

static void test_plan()
{
    timer::Scene a;
    a.seconds = 300;
    a.look = 2;
    a.fraction = 0.5f;
    a.buttons = 0;
    a.shown = 1;
    a.pin = 0;
    timer::Scene b = a;
    timer::RingGeometry g;
    timer::RingStyle st = timer::ring_style_normal();
    b.pin = 1;
    timer::RedrawPlan p = timer::plan_redraw(a, b, false, g, st);
    CHECK(p.mask == timer::PLAN_PIN && !p.set_shown, "pinning draws only the pin, got 0x%x", p.mask);
    p = timer::plan_redraw(b, a, false, g, st);
    CHECK(p.mask == timer::PLAN_PIN, "unpinning (or browsing off the pinned video) draws only the pin, got 0x%x", p.mask);
    b = a;
    b.shown = 0;
    p = timer::plan_redraw(a, b, false, g, st);
    CHECK(p.mask == 0 && p.set_shown, "hiding the controls hides the pin without drawing it, got 0x%x", p.mask);
    CHECK((timer::plan_redraw(a, a, true, g, st).mask & timer::PLAN_PIN) != 0, "forced: the pin too");
    CHECK(timer::PLAN_PIN != timer::PLAN_BUTTONS && timer::PLAN_PIN != timer::PLAN_DIGITS &&
          (timer::PLAN_PIN & timer::PLAN_RING) == 0, "the pin's own bit");
    printf("ok   Timer: a pin change draws only the pin; showing and hiding it draws nothing\n");
}

int main()
{
    test_tap_toggles_mode();
    test_last_video_saved_only_on_change();
    test_restart();
    test_no_auto_advance();
    test_reveal();
    test_icon();
    test_timer_place();
    test_aerials_place();
    test_plan();
    if (s_failures != 0) {
        printf("%d check(s) failed\n", s_failures);
        return 1;
    }
    printf("all pin tests passed\n");
    return 0;
}
