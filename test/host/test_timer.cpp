#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include "timer_draw.hpp"
#include "timer_layout.hpp"
#include "timer_logic.hpp"

using namespace esp_brookesia::apps::timer;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

constexpr int64_t S = 1000;
constexpr int64_t M = 60 * S;

static void press(TimerModel &m, Key k, int64_t now)
{
    m.on_key(k, KeyEvent::PRESS, now);
}

static void test_steps_and_limits()
{
    CHECK(step_down(10 * M, M) == 9 * M, "10:00 less a minute");
    CHECK(step_down(M + 30 * S, M) == M, "1:30 less a minute stops at 1:00, got %lld", (long long)step_down(M + 30 * S, M));
    CHECK(step_down(30 * S, M) == 30 * S, "0:30 stays (a step never adds time)");
    CHECK(step_up(98 * M + 30 * S, M) == 99 * M, "98:30 plus a minute stops at 99:00");
    CHECK(step_up(5 * M + 10 * S, 2 * M) == 7 * M + 10 * S, "5:10 plus two minutes keeps the seconds");

    TimerModel m(1);
    press(m, Key::FIRST, 0);
    CHECK(m.full_minutes() == 1, "set: 1:00 is the floor, got %d", m.full_minutes());
    TimerModel big(99);
    press(big, Key::LAST, 0);
    CHECK(big.full_minutes() == 99, "set: 99:00 is the ceiling, got %d", big.full_minutes());
    TimerModel clamp_open(250);
    CHECK(clamp_open.full_minutes() == 99, "a saved value past 99 opens as 99");
    TimerModel zero(0);
    CHECK(zero.full_minutes() == 1, "a saved 0 opens as 1");
    printf("ok   steps and the 1:00 to 99:00 limits\n");
}

static void test_set_and_start()
{
    TimerModel m(7);
    CHECK(m.state() == TimerState::SET, "opens on set");
    CHECK(m.remaining_ms(0) == 7 * M, "shows the last used time");
    for (int i = 0; i < 3; i++) {
        press(m, Key::LAST, 0);
    }
    CHECK(m.full_minutes() == 10, "three Last presses: 10, got %d", m.full_minutes());
    press(m, Key::FIRST, 0);
    CHECK(m.full_minutes() == 9, "First on set: a minute less");
    press(m, Key::MIDDLE, 1000);
    CHECK(m.state() == TimerState::RUNNING, "Middle starts it");
    CHECK(m.remaining_ms(1000 + 61 * S) == 8 * M - S, "runs down: 7:59 left after 61 s");
    printf("ok   set: First and Last change the full time, Middle starts it\n");
}

static void test_pause_resume_and_first_restart()
{
    TimerModel m(20);
    press(m, Key::MIDDLE, 0);
    press(m, Key::MIDDLE, 10 * M);
    CHECK(m.state() == TimerState::PAUSED, "Middle pauses");
    CHECK(m.remaining_ms(15 * M) == 10 * M, "paused: the time stays at 10:00");
    press(m, Key::MIDDLE, 15 * M);
    CHECK(m.state() == TimerState::RUNNING, "Middle runs it again");
    CHECK(m.remaining_ms(16 * M) == 9 * M, "resumes from where it paused");

    // First while running: pause and go back to the full time; Middle runs it from the full time.
    press(m, Key::FIRST, 16 * M);
    CHECK(m.state() == TimerState::PAUSED, "First while running pauses");
    CHECK(m.remaining_ms(16 * M) == 20 * M, "First while running goes back to 20:00, got %lld",
          (long long)m.remaining_ms(16 * M));
    CHECK(m.ring_fraction(16 * M) == 0.0f, "and the ring is empty again");
    press(m, Key::MIDDLE, 17 * M);
    CHECK(m.remaining_ms(17 * M + 1 * S) == 20 * M - S, "Middle runs it from 20:00");
    printf("ok   Middle pauses and resumes, First while running restarts at the full time\n");
}

static void test_first_and_last_work_from_the_full_time()
{
    // 20:00 timer running, at 16:56 left (3:04 gone).
    int64_t t = 3 * M + 4 * S;
    TimerModel a(20);
    press(a, Key::MIDDLE, 0);
    CHECK(a.remaining_ms(t) == 16 * M + 56 * S, "running at 16:56");
    press(a, Key::FIRST, t);
    CHECK(a.state() == TimerState::PAUSED, "First while running pauses");
    CHECK(a.remaining_ms(t) == 20 * M, "First from 16:56 gives 20:00, got %lld", (long long)a.remaining_ms(t));
    CHECK(a.full_minutes() == 20, "and no minute step on that press, got %d", a.full_minutes());
    CHECK(a.ring_fraction(t) == 0.0f, "the ring is reset");
    press(a, Key::FIRST, t);
    CHECK(a.remaining_ms(t) == 19 * M && a.full_minutes() == 19, "a second First gives 19:00 and the full time follows, got %d",
          a.full_minutes());
    CHECK(a.ring_fraction(t) == 0.0f, "ring still empty");

    TimerModel b(20);
    press(b, Key::MIDDLE, 0);
    press(b, Key::LAST, t);
    CHECK(b.state() == TimerState::PAUSED, "Last while running pauses");
    CHECK(b.remaining_ms(t) == 21 * M, "Last from 16:56 gives 21:00, got %lld", (long long)b.remaining_ms(t));
    CHECK(b.full_minutes() == 21, "21:00 is the full time, got %d", b.full_minutes());
    CHECK(b.ring_fraction(t) == 0.0f, "the ring is reset");
    press(b, Key::MIDDLE, t);
    CHECK(b.remaining_ms(t + S) == 21 * M - S, "Middle runs it from 21:00");

    // Paused part way (Middle at 16:56): the same two results.
    TimerModel c(20);
    press(c, Key::MIDDLE, 0);
    press(c, Key::MIDDLE, t);
    CHECK(c.state() == TimerState::PAUSED && c.remaining_ms(t) == 16 * M + 56 * S, "paused at 16:56");
    TimerModel d = c;
    press(c, Key::FIRST, t);
    CHECK(c.remaining_ms(t) == 20 * M && c.full_minutes() == 20, "paused at 16:56, First: 20:00, got %lld",
          (long long)c.remaining_ms(t));
    CHECK(c.ring_fraction(t) == 0.0f, "ring reset");
    press(c, Key::FIRST, t);
    CHECK(c.remaining_ms(t) == 19 * M && c.full_minutes() == 19, "then 19:00");
    press(d, Key::LAST, t);
    CHECK(d.remaining_ms(t) == 21 * M && d.full_minutes() == 21, "paused at 16:56, Last: 21:00, got %lld",
          (long long)d.remaining_ms(t));
    CHECK(d.ring_fraction(t) == 0.0f, "ring reset");

    // Paused at the full time: the full time follows, as on set.
    TimerModel r(20);
    press(r, Key::MIDDLE, 0);
    press(r, Key::FIRST, 5 * M);
    press(r, Key::LAST, 5 * M);
    CHECK(r.remaining_ms(5 * M) == 21 * M, "paused at 20:00, Last: 21:00");
    CHECK(r.full_minutes() == 21, "and 21 becomes the full time, got %d", r.full_minutes());
    CHECK(r.ring_fraction(5 * M) == 0.0f, "the ring stays empty");
    printf("ok   First and Last on a moved timer work from the full time\n");
}

static void test_presses_snap_to_full_minutes()
{
    TimerModel m(10);
    press(m, Key::LAST, 0);
    CHECK(m.full_minutes() == 11, "Last: 10 up to 11");
    press(m, Key::FIRST, 0);
    press(m, Key::FIRST, 0);
    CHECK(m.full_minutes() == 9, "First twice: 9, got %d", m.full_minutes());

    TimerModel lim(1);
    press(lim, Key::FIRST, 0);
    CHECK(lim.full_minutes() == 1, "First stays at 1:00");
    TimerModel top(99);
    press(top, Key::LAST, 0);
    CHECK(top.full_minutes() == 99, "Last stays at 99:00");

    TimerModel lo(1);
    press(lo, Key::MIDDLE, 0);
    press(lo, Key::FIRST, 10 * S);
    CHECK(lo.remaining_ms(10 * S) == M && lo.full_minutes() == 1, "moved at 1:00 full: First resets, stays 1:00");
    TimerModel hi(99);
    press(hi, Key::MIDDLE, 0);
    press(hi, Key::LAST, 10 * S);
    CHECK(hi.remaining_ms(10 * S) == 99 * M && hi.full_minutes() == 99, "moved at 99:00 full: Last resets, stays 99:00");

    CHECK(snap_up(7 * M + 23 * S, M) == 8 * M && snap_up(7 * M, M) == 8 * M, "snap_up to a full minute");
    CHECK(snap_down(7 * M + 23 * S, M) == 7 * M && snap_down(7 * M, M) == 6 * M, "snap_down to a full minute");
    printf("ok   single presses step to full minutes\n");
}

static void test_ring_fraction_and_rescale()
{
    TimerModel m(10);
    CHECK(m.ring_fraction(0) == 0.0f, "set: empty ring");
    press(m, Key::MIDDLE, 0);
    CHECK(std::fabs(m.ring_fraction(5 * M) - 0.5f) < 1e-4f, "half way: half the ring filled");
    CHECK(std::fabs(m.ring_fraction(9 * M) - 0.9f) < 1e-4f, "a minute left: nine tenths filled");
    // Last at 6:00 left of 12:00 resets to 12:00 and goes to 13:00; the ring is empty over the new scale.
    TimerModel w(12);
    press(w, Key::MIDDLE, 0);
    press(w, Key::LAST, 6 * M);
    CHECK(w.ring_fraction(6 * M) == 0.0f, "reset: the ring is empty, got %f", w.ring_fraction(6 * M));
    press(w, Key::MIDDLE, 6 * M);
    CHECK(std::fabs(w.ring_fraction(6 * M + 6 * M + 30 * S) - 0.5f) < 1e-4f, "then it fills over the new 13:00 scale, got %f",
          w.ring_fraction(6 * M + 6 * M + 30 * S));
    CHECK(w.full_minutes() == 13, "the full time is 13");
    printf("ok   the ring fills with the time gone over the full time, reset by First and Last\n");
}

static void test_ringing_and_again()
{
    TimerModel m(1);
    press(m, Key::MIDDLE, 0);
    CHECK(!m.tick(M - 1), "not yet at 59.999 s");
    CHECK(m.tick(M), "rings at 0:00");
    CHECK(m.state() == TimerState::RINGING, "ringing");
    CHECK(m.remaining_ms(M + 5 * S) == 0, "shows 0:00 while ringing");
    CHECK(m.ring_fraction(M) == 1.0f, "the whole ring pulses");
    // Any key only stops it: Last does not add a minute here.
    press(m, Key::LAST, 2 * M);
    CHECK(m.state() == TimerState::SET, "any key stops the chime");
    CHECK(m.remaining_ms(2 * M) == M, "and shows the same time again, got %lld", (long long)m.remaining_ms(2 * M));
    // The hold that started on the stop press does nothing.
    m.on_key(Key::LAST, KeyEvent::REPEAT, 2 * M + 700);
    CHECK(m.full_minutes() == 1, "a hold after the stop press does not adjust, got %d", m.full_minutes());
    press(m, Key::MIDDLE, 3 * M);
    CHECK(m.state() == TimerState::RUNNING, "after it rang, Middle runs the same time again");
    CHECK(m.remaining_ms(3 * M) == M, "from 1:00");

    TimerModel f(2);
    press(f, Key::MIDDLE, 0);
    press(f, Key::FIRST, 3 * M);  // the key comes after the deadline: it rang first, so First only stops it
    CHECK(f.state() == TimerState::SET, "a key after the deadline stops the ringing");
    CHECK(f.full_minutes() == 2, "and does not change the time");
    printf("ok   at 0:00 it rings until any key, then Middle runs the same time again\n");
}

static void hold(TimerModel &m, Key k, int steps, int64_t t)
{
    for (int i = 0; i < steps; i++) {
        m.on_key(k, KeyEvent::REPEAT, t + 600 + 350 * i);
    }
}

static void test_holds_step_five_minutes()
{
    // Set: the press adds a minute, each hold step goes to the next multiple of 5: 10, 11, 15, 20.
    TimerModel m(10);
    press(m, Key::LAST, 0);
    CHECK(m.full_minutes() == 11, "press: 11, got %d", m.full_minutes());
    hold(m, Key::LAST, 1, 0);
    CHECK(m.full_minutes() == 15, "first hold step: 15, got %d", m.full_minutes());
    hold(m, Key::LAST, 1, 10000);
    CHECK(m.full_minutes() == 20, "next hold step: 20, got %d", m.full_minutes());
    TimerModel t(10);
    press(t, Key::FIRST, 0);
    press(t, Key::LAST, 0);
    CHECK(t.full_minutes() == 10, "back at 10");
    hold(t, Key::LAST, 2, 0);
    CHECK(t.full_minutes() == 20, "from 10:00 a hold goes 15:00, 20:00, got %d", t.full_minutes());

    // Holding First down from 17 goes 16 (the press), 15, 10, 5, then 1 and stays.
    TimerModel d(17);
    press(d, Key::FIRST, 0);
    int expect[] = {15, 10, 5, 1, 1};
    for (int i = 0; i < 5; i++) {
        hold(d, Key::FIRST, 1, 1000 * i);
        CHECK(d.full_minutes() == expect[i], "hold step %d down: %d, got %d", i, expect[i], d.full_minutes());
    }
    // The top: from 96 the press makes 97, the hold step 99, and 99 stays.
    TimerModel top(96);
    press(top, Key::LAST, 0);
    hold(top, Key::LAST, 2, 0);
    CHECK(top.full_minutes() == 99, "96 up goes to 99, got %d", top.full_minutes());
    m.on_key(Key::MIDDLE, KeyEvent::REPEAT, 5000);
    CHECK(m.state() == TimerState::SET, "Middle never repeats");

    // Holding First while running: the press pauses at the full time, the hold then snaps down: 20:00 to 15:00.
    TimerModel r(20);
    press(r, Key::MIDDLE, 0);
    press(r, Key::FIRST, 3 * M + 4 * S);
    CHECK(r.remaining_ms(3 * M) == 20 * M, "the First press goes back to 20:00");
    r.on_key(Key::FIRST, KeyEvent::REPEAT, 3 * M + 600);
    CHECK(r.state() == TimerState::PAUSED, "still paused");
    CHECK(r.remaining_ms(3 * M) == 15 * M && r.full_minutes() == 15, "20:00 less 5: 15:00, got %lld", (long long)r.remaining_ms(3 * M));

    // Holding Last from 16:56 running: the press gives 21:00, the holds go 25:00, 30:00, all paused.
    TimerModel l(20);
    press(l, Key::MIDDLE, 0);
    int64_t tt = 3 * M + 4 * S;
    press(l, Key::LAST, tt);
    CHECK(l.state() == TimerState::PAUSED && l.remaining_ms(tt) == 21 * M, "Last from 16:56: 21:00 paused");
    hold(l, Key::LAST, 1, tt);
    CHECK(l.remaining_ms(tt) == 25 * M && l.full_minutes() == 25, "first hold step: 25:00, got %lld", (long long)l.remaining_ms(tt));
    hold(l, Key::LAST, 1, tt + 1000);
    CHECK(l.state() == TimerState::PAUSED && l.remaining_ms(tt) == 30 * M, "next hold step: 30:00");
    CHECK(l.ring_fraction(tt) == 0.0f, "ring reset");

    // Holding First from 16:56 running: 20:00 (press), 15:00, 10:00.
    TimerModel f(20);
    press(f, Key::MIDDLE, 0);
    press(f, Key::FIRST, tt);
    hold(f, Key::FIRST, 2, tt);
    CHECK(f.remaining_ms(tt) == 10 * M && f.full_minutes() == 10, "hold from 16:56 running: 20, 15, 10, got %lld", (long long)f.remaining_ms(tt));

    // A hold step that arrives while running (resumed mid hold) resets to the full time and steps from there.
    TimerModel h(20);
    press(h, Key::MIDDLE, 0);
    h.on_key(Key::LAST, KeyEvent::PRESS, 0);
    press(h, Key::MIDDLE, 1000);
    press(h, Key::MIDDLE, 1500);
    press(h, Key::MIDDLE, 2000);
    h.on_key(Key::LAST, KeyEvent::REPEAT, 3000);
    CHECK(h.state() == TimerState::PAUSED, "a hold step while running pauses");
    CHECK(h.remaining_ms(3000) == 25 * M, "and steps up from the full time, got %lld", (long long)h.remaining_ms(3000));
    printf("ok   a hold snaps to the next multiple of 5 minutes from the full time, within the limits; Middle never repeats\n");
}

static void test_key_hold_events()
{
    KeyHold k(false);
    KeyEvent ev;
    CHECK(!k.update(false, 0, &ev), "nothing while up");
    CHECK(k.update(true, 100, &ev) && ev == KeyEvent::PRESS, "First and Last act when pressed");
    CHECK(!k.update(true, 699, &ev), "no repeat before 600 ms");
    CHECK(k.update(true, 700, &ev) && ev == KeyEvent::REPEAT, "the first repeat at 600 ms");
    CHECK(!k.update(true, 1049, &ev), "next repeat not before 350 ms more");
    CHECK(k.update(true, 1050, &ev) && ev == KeyEvent::REPEAT, "then every 350 ms");
    CHECK(!k.update(false, 1100, &ev), "release does nothing");
    CHECK(k.update(true, 2000, &ev) && ev == KeyEvent::PRESS, "a new press");

    KeyHold mid(true);
    CHECK(!mid.update(true, 0, &ev), "Middle does nothing when pressed");
    CHECK(!mid.update(true, 650, &ev), "nor while held");
    CHECK(mid.update(false, 300, &ev) && ev == KeyEvent::PRESS, "a short Middle press acts on release");
    CHECK(!mid.update(true, 1000, &ev), "pressed again");
    for (uint32_t t = 1020; t < 6000; t += 20) {
        CHECK(!mid.update(true, t, &ev), "a long Middle press never repeats (it powers the board off)");
    }
    CHECK(!mid.update(false, 6000, &ev), "and does nothing on release");
    CHECK(!mid.update(true, 7000, &ev), "pressed for exactly LONG_MS");
    CHECK(!mid.update(false, 7000 + KeyHold::LONG_MS, &ev), "counts as long");
    printf("ok   key holds: First and Last on press and repeat, Middle only on a short press\n");
}

static void test_layout()
{
    // The digits' cap box is centered on the screen's middle, and the buttons sit centered between the digits'
    // baseline and the ring's inner edge.
    int cap_top = DIGITS_Y + DIGITS_BASELINE - DIGITS_CAP;
    int cap_bottom = DIGITS_Y + DIGITS_BASELINE;
    CHECK(std::abs((cap_top + cap_bottom) / 2 - SCREEN / 2) <= 1, "digits centered at y 240, got %d", (cap_top + cap_bottom) / 2);
    int above = (BTN_CENTER_Y - BTN_CIRCLE / 2) - cap_bottom;
    int below = RING_INNER_EDGE - (BTN_CENTER_Y + BTN_CIRCLE / 2);
    CHECK(std::abs(above - below) <= 1, "buttons centered below the digits: %d above, %d below", above, below);
    CHECK(BTN_PIC_X + BTN_PIC_W / 2 == SCREEN / 2, "buttons centered across");
    CHECK(SCREEN / 2 - BTN_STEP - BTN_CHEV_W_PX / 2 - 30 == 20, "the chevrons sit 20 px inside the ringing ring's inner edge");
    // The widest time fits inside the ringing ring's inner edge (center line 20 px in, 20 px wide) with 16 px to spare.
    int inner_left = 20 + 10;
    CHECK(DIGITS_TEXT_MAX_W <= SCREEN - 2 * (inner_left + 16), "99:59 is %d px wide, room for %d", DIGITS_TEXT_MAX_W,
          SCREEN - 2 * (inner_left + 16));
    CHECK(DIGITS_W >= DIGITS_TEXT_MAX_W + 2 * DIGITS_MARGIN, "the digits picture holds the widest time and its shadow");
    // The pictures stay clear of the top and bottom ring strips and of each other.
    Rect top = ring_strip(0);
    Rect bottom = ring_strip(2);
    CHECK(DIGITS_Y >= top.y + top.h, "digits below the top strip");
    CHECK(DIGITS_Y + DIGITS_H <= BTN_PIC_Y, "digits end above the buttons' picture, %d vs %d", DIGITS_Y + DIGITS_H, BTN_PIC_Y);
    CHECK(BTN_PIC_Y + BTN_PIC_H <= bottom.y, "buttons above the bottom strip, %d vs %d", BTN_PIC_Y + BTN_PIC_H, bottom.y);
    CHECK(BTN_PIC_X >= 0 && BTN_PIC_Y >= DIGITS_Y + DIGITS_H, "buttons inside the screen, below the digits");
    // ‹ − play + ›: five centers evenly spaced and mirrored about the middle, the chevrons where they were.
    int xs[ROW_COUNT];
    for (int i = 0; i < ROW_COUNT; i++) {
        xs[i] = button_center_x(ROW_BUTTONS[i]);
    }
    CHECK(xs[2] == SCREEN / 2, "play in the middle");
    CHECK(xs[0] == 62 && xs[4] == 418, "the chevrons stay at x 62 and 418, got %d and %d", xs[0], xs[4]);
    for (int i = 0; i < ROW_COUNT; i++) {
        CHECK(xs[i] + xs[ROW_COUNT - 1 - i] == SCREEN, "control %d mirrors control %d", i, ROW_COUNT - 1 - i);
    }
    for (int i = 1; i < ROW_COUNT; i++) {
        CHECK(std::abs((xs[i] - xs[i - 1]) - BTN_STEP_PM) <= 1, "evenly spaced: %d to %d is %d px", i - 1, i,
              xs[i] - xs[i - 1]);
    }
    // The icons fit in the picture with room for their shadow.
    ButtonsGeom bg = buttons_geom();
    CHECK(bg.cx_prev - BTN_CHEV_W / 2 >= BTN_MARGIN && bg.cx_next + BTN_CHEV_W / 2 <= BTN_PIC_W - BTN_MARGIN,
          "the chevrons and their shadow fit the picture");
    CHECK(BTN_PIC_X + (int)bg.cx_minus == xs[1] && BTN_PIC_X + (int)bg.cx_plus == xs[3] &&
              BTN_PIC_X + (int)bg.cx_mid == xs[2],
          "the drawn icons sit on the touch targets' centers");
    printf("ok   the digits sit at the screen's middle, the five controls evenly spaced below, all clear of the ring\n");
}

static void test_taps_and_text()
{
    int cy = BTN_CENTER_Y;
    // Each control's target holds its center and its whole zone, and only it.
    const char *names[] = {"previous", "minus", "play", "plus", "next"};
    for (int i = 0; i < ROW_COUNT; i++) {
        Button b = ROW_BUTTONS[i];
        HitZone z = button_zone(b);
        int cx = button_center_x(b);
        CHECK(tap_button(cx, cy, cx + 3, cy - 2) == b, "a tap on the %s icon hits it", names[i]);
        CHECK(z.x1 - z.x0 >= 70 && z.y1 - z.y0 >= 70, "the %s target is %d x %d, a finger's size", names[i], z.x1 - z.x0,
              z.y1 - z.y0);
        CHECK(z.x0 <= cx - 35 && z.x1 >= cx + 35, "the %s target reaches 35 px each side of its icon", names[i]);
        CHECK(button_at(z.x0, z.y0) == b && button_at(z.x1 - 1, z.y1 - 1) == b, "the %s target's corners hit it",
              names[i]);
        CHECK(button_at(z.x0, z.y0 - 1) == Button::NONE && button_at(z.x0, z.y1) == Button::NONE,
              "just above and below the %s target: nothing", names[i]);
        if (i > 0) {
            HitZone left = button_zone(ROW_BUTTONS[i - 1]);
            CHECK(left.x1 < z.x0, "a gap between the %s and %s targets", names[i - 1], names[i]);
            for (int x = left.x1; x < z.x0; x++) {
                CHECK(button_at(x, cy) == Button::NONE, "x %d, between %s and %s: nothing", x, names[i - 1], names[i]);
            }
            CHECK(button_at(left.x1 - 1, cy) == ROW_BUTTONS[i - 1] && button_at(z.x0, cy) == b,
                  "the gap between %s and %s ends exactly at their targets", names[i - 1], names[i]);
        }
    }
    // Every x on the row maps to exactly the zone that holds it.
    for (int x = 0; x < SCREEN; x++) {
        Button want = Button::NONE;
        for (Button b : ROW_BUTTONS) {
            HitZone z = button_zone(b);
            if (x >= z.x0 && x < z.x1) {
                CHECK(want == Button::NONE, "x %d is in two targets", x);
                want = b;
            }
        }
        CHECK(button_at(x, cy) == want, "x %d maps to its zone", x);
    }
    CHECK(tap_button(2, cy, 2, cy) == Button::PREV && tap_button(477, cy, 477, cy) == Button::NEXT,
          "the chevrons' targets reach the screen edges");
    CHECK(tap_button(240, 100, 240, 100) == Button::NONE, "a tap elsewhere does nothing");
    CHECK(tap_button(100, 240, 104, 238) == Button::NONE, "the old left half does nothing now");
    CHECK(tap_button(240, 470, 240, 300) == Button::NONE, "a swipe up (home) is not a tap");
    CHECK(tap_button(240, cy, 330, cy) == Button::NONE, "a sideways swipe off a button is not a tap");
    CHECK(middle_shows_pause(TimerState::RUNNING), "running: two bars");
    CHECK(!middle_shows_pause(TimerState::SET) && !middle_shows_pause(TimerState::PAUSED) &&
              !middle_shows_pause(TimerState::RINGING),
          "set, paused and rang: the play triangle");
    CHECK(BTN_CENTER_Y - BTN_TARGET_H / 2 >= DIGITS_BOTTOM && BTN_CENTER_Y + BTN_TARGET_H / 2 <= SCREEN - RING_STRIP,
          "targets between the digits and the bottom strip: %d to %d", BTN_CENTER_Y - BTN_TARGET_H / 2,
          BTN_CENTER_Y + BTN_TARGET_H / 2);

    char buf[8];
    format_time(display_seconds(10 * M), buf, sizeof(buf));
    CHECK(strcmp(buf, "10:00") == 0, "10:00, got %s", buf);
    format_time(display_seconds(10 * M - 1), buf, sizeof(buf));
    CHECK(strcmp(buf, "10:00") == 0, "rounds up: 10:00 until a full second passed, got %s", buf);
    format_time(display_seconds(10 * M - S), buf, sizeof(buf));
    CHECK(strcmp(buf, "9:59") == 0, "no leading zero under ten minutes, got %s", buf);
    format_time(display_seconds(0), buf, sizeof(buf));
    CHECK(strcmp(buf, "0:00") == 0, "0:00, got %s", buf);
    format_time(display_seconds(99 * M), buf, sizeof(buf));
    CHECK(strcmp(buf, "99:00") == 0, "99:00, got %s", buf);
    printf("ok   taps pick one of the five targets, gaps do nothing, times show as M:SS or MM:SS\n");
}

/* ---------- drawing ---------- */

struct Pic {
    std::vector<uint16_t> color;
    std::vector<uint8_t> alpha;
    std::vector<uint16_t> span;
    Canvas cv;

    Pic(int x, int y, int w, int h, int alpha_max)
        : color((size_t)w * h), alpha((size_t)w * h), span((size_t)h * 2)
    {
        cv.x = x;
        cv.y = y;
        cv.w = w;
        cv.h = h;
        cv.color = color.data();
        cv.alpha = alpha.data();
        cv.span = span.data();
        cv.alpha_max = alpha_max;
    }

    int a(int sx, int sy) const  // by screen position
    {
        return alpha[(size_t)(sy - cv.y) * cv.w + (sx - cv.x)];
    }

    int gray(int sx, int sy) const  // the green channel, 0..63
    {
        return (color[(size_t)(sy - cv.y) * cv.w + (sx - cv.x)] >> 5) & 0x3F;
    }
};

static Pic full_screen_ring(const RingStyle &st, float fraction)
{
    Pic p(0, 0, SCREEN, SCREEN, 255);
    draw_ring(p.cv, RingGeometry{}, st, fraction);
    return p;
}

// One touch: the finger goes down at t and comes up on `hit` 80 ms later. Returns what acted.
static Button touch(TimerModel &m, ButtonPanel &pn, Button hit, int64_t t)
{
    pn.touch_down(t);
    return tap_input(m, pn, hit, t + 80);
}

static void test_buttons_show_on_touch()
{
    ButtonPanel fresh;
    CHECK(!fresh.shown(0), "before anything: hidden");
    ButtonPanel op;
    op.show(0);
    CHECK(op.shown(2999) && !op.shown(3000), "the app opens with them shown for 3 s");

    // All three hide together after the timeout in every state: set, running, paused, after it rang.
    TimerModel m(10);
    ButtonPanel pn;
    pn.show(0);
    CHECK(!pn.shown(3000) && (m.state() == TimerState::SET), "set: hidden after 3 s, the play button too");
    pn.touch_down(10 * S);
    CHECK(pn.shown(10 * S), "a touch shows them as the finger goes down, before it comes up");
    CHECK(tap_input(m, pn, Button::PLAY, 10 * S + 80) == Button::NONE && (m.state() == TimerState::SET),
          "the first tap only shows them, it does not start the timer");
    CHECK(touch(m, pn, Button::PLAY, 11 * S) == Button::PLAY && (m.state() == TimerState::RUNNING),
          "the next tap starts it");
    CHECK(pn.shown(11 * S + 80 + 999) && !pn.shown(11 * S + 80 + 1000), "after a tap starts it: hidden after 1 s");
    CHECK(touch(m, pn, Button::PLAY, 20 * S) == Button::NONE && (m.state() == TimerState::RUNNING),
          "running and hidden: a tap only shows them");
    CHECK(touch(m, pn, Button::PLAY, 21 * S) == Button::PLAY && (m.state() == TimerState::PAUSED), "then pauses");
    CHECK(pn.shown(21 * S + 80 + 2999), "paused: shown for 3 s");
    CHECK(!pn.shown(21 * S + 80 + 3000) && (m.state() == TimerState::PAUSED),
          "paused: hidden after 3 s, the play button too");
    CHECK(touch(m, pn, Button::PREV, 30 * S) == Button::NONE, "a tap on the hidden previous button does nothing");
    CHECK(touch(m, pn, Button::NEXT, 31 * S) == Button::NEXT, "now a tap acts");
    CHECK(pn.shown(31 * S + 80 + 2999) && !pn.shown(31 * S + 80 + 3000), "and the 3 s start again from it");
    CHECK(touch(m, pn, Button::NONE, 40 * S) == Button::NONE && pn.shown(40 * S + 2000),
          "a tap elsewhere only shows them");
    CHECK(touch(m, pn, Button::NONE, 41 * S) == Button::NONE, "and a tap elsewhere never acts");
    pn.touch_down(50 * S);
    CHECK(pn.shown(50 * S + 2999) && (pn.tap(Button::PLAY, 50 * S + 2900) == Button::NONE),
          "a touch that went down on hidden buttons does not act, however long it is held");

    TimerModel r(1);
    ButtonPanel pr;
    pr.show(0);
    press(r, Key::MIDDLE, 0);
    r.tick(1 * M);
    CHECK(r.state() == TimerState::RINGING && !pr.shown(1 * M), "ringing: hidden");
    CHECK(touch(r, pr, Button::PLAY, 1 * M + 5 * S) == Button::NONE && (r.state() == TimerState::RINGING),
          "ringing and hidden: a tap only shows them");
    CHECK(touch(r, pr, Button::PLAY, 1 * M + 6 * S) == Button::PLAY && (r.state() == TimerState::SET),
          "the next tap on play stops the chime");
    CHECK(!pr.shown(1 * M + 6 * S + 80 + 3000), "after it rang: hidden after 3 s");

    // The keys never show, hide or extend them.
    TimerModel k(10);
    ButtonPanel pk;
    pk.show(0);
    key_input(k, pk, Key::MIDDLE, KeyEvent::PRESS, 100 * S);
    CHECK((k.state() == TimerState::RUNNING) && !pk.shown(100 * S), "a key press with the buttons hidden leaves them hidden");
    key_input(k, pk, Key::LAST, KeyEvent::PRESS, 101 * S);
    key_input(k, pk, Key::LAST, KeyEvent::REPEAT, 102 * S);
    CHECK(!pk.shown(102 * S), "First, Last and their holds do not show them either");
    pk.touch_down(200 * S);
    CHECK(pk.tap(Button::NONE, 200 * S + 80) == Button::NONE, "a touch shows them");
    key_input(k, pk, Key::MIDDLE, KeyEvent::PRESS, 200 * S + 500);
    CHECK((k.state() == TimerState::RUNNING) && pk.shown(202 * S),
          "a key that starts the timer while they show does not cut them to 1 s");
    key_input(k, pk, Key::FIRST, KeyEvent::PRESS, 203 * S);
    CHECK(pk.shown(203 * S + 79) && !pk.shown(203 * S + 80), "nor does a key extend them: the touch's 3 s stand");
    printf("ok   the buttons show on a touch only and all hide together after the timeout\n");
}

// The same timer driven twice, once by the keys and once by taps on − and +: after each step both show the
// same state, time, full time and ring.
struct Twins {
    TimerModel keys;
    TimerModel taps;
    ButtonPanel panel;

    explicit Twins(int minutes) : keys(minutes), taps(minutes) {}

    void middle(int64_t t)
    {
        press(keys, Key::MIDDLE, t);
        press(taps, Key::MIDDLE, t);
    }

    // A First (−) or Last (+) press against a tap on the shown buttons.
    Button step(bool up, int64_t t)
    {
        press(keys, up ? Key::LAST : Key::FIRST, t);
        panel.show(t - 100);
        panel.touch_down(t - 80);
        return tap_input(taps, panel, up ? Button::PLUS : Button::MINUS, t);
    }

    bool same(int64_t t) const
    {
        return (keys.state() == taps.state()) && (keys.remaining_ms(t) == taps.remaining_ms(t)) &&
               (keys.full_minutes() == taps.full_minutes()) && (keys.ring_fraction(t) == taps.ring_fraction(t));
    }
};

static void test_minus_plus_taps()
{
    int64_t t = 3 * M + 4 * S;  // a 20:00 timer at 16:56
    // Running at 16:56: − gives 20:00 paused with the ring reset, a second − 19:00.
    Twins a(20);
    a.middle(0);
    CHECK(a.step(false, t) == Button::MINUS, "a tap on shown − acts");
    CHECK(a.same(t), "− while running does what First does");
    CHECK(a.taps.state() == TimerState::PAUSED && a.taps.remaining_ms(t) == 20 * M && a.taps.ring_fraction(t) == 0.0f,
          "− at 16:56 running: 20:00 paused, ring reset, got %lld", (long long)a.taps.remaining_ms(t));
    a.step(false, t + S);
    CHECK(a.same(t + S) && a.taps.remaining_ms(t + S) == 19 * M && a.taps.full_minutes() == 19, "a second −: 19:00");
    // Running at 16:56: + gives 21:00 paused.
    Twins b(20);
    b.middle(0);
    CHECK(b.step(true, t) == Button::PLUS, "a tap on shown + acts");
    CHECK(b.same(t) && b.taps.state() == TimerState::PAUSED && b.taps.remaining_ms(t) == 21 * M &&
              b.taps.full_minutes() == 21 && b.taps.ring_fraction(t) == 0.0f,
          "+ at 16:56 running: 21:00 paused, ring reset, got %lld", (long long)b.taps.remaining_ms(t));
    // Paused at 16:56: the same two results.
    Twins c(20);
    c.middle(0);
    c.middle(t);
    Twins d = c;
    c.step(false, t + S);
    CHECK(c.same(t + S) && c.taps.remaining_ms(t + S) == 20 * M && c.taps.ring_fraction(t + S) == 0.0f,
          "paused at 16:56, −: 20:00 with the ring reset");
    d.step(true, t + S);
    CHECK(d.same(t + S) && d.taps.remaining_ms(t + S) == 21 * M && d.taps.full_minutes() == 21,
          "paused at 16:56, +: 21:00");
    // Set: a minute down or up, the full time follows, never past 1:00 or 99:00; − and + never start it.
    Twins e(10);
    for (int i = 0; i < 3; i++) {
        e.step(true, (i + 1) * S);
    }
    CHECK(e.same(4 * S) && e.taps.full_minutes() == 13 && e.taps.state() == TimerState::SET, "set: three + give 13:00");
    e.step(false, 5 * S);
    CHECK(e.same(5 * S) && e.taps.full_minutes() == 12, "and − 12:00");
    Twins lo(1);
    lo.step(false, S);
    Twins hi(99);
    hi.step(true, S);
    CHECK(lo.same(S) && lo.taps.full_minutes() == 1 && hi.same(S) && hi.taps.full_minutes() == 99, "1:00 and 99:00 hold");
    // Ringing: − or + only stops the chime, as a key does.
    Twins r(1);
    r.middle(0);
    r.keys.tick(M);
    r.taps.tick(M);
    r.step(true, M + S);
    CHECK(r.same(M + S) && r.taps.state() == TimerState::SET && r.taps.full_minutes() == 1,
          "ringing: + stops the chime and changes nothing else");
    // A tap is one press: it does not cut the buttons' time to 1 s, and on hidden buttons it does nothing.
    TimerModel m(10);
    ButtonPanel pn;
    CHECK(touch(m, pn, Button::PLUS, 10 * S) == Button::NONE && m.full_minutes() == 10, "+ on hidden buttons only shows them");
    CHECK(touch(m, pn, Button::PLUS, 11 * S) == Button::PLUS && m.full_minutes() == 11, "then + adds a minute");
    CHECK(pn.shown(11 * S + 80 + 2999) && !pn.shown(11 * S + 80 + 3000), "and the buttons stay 3 s");
    CHECK(touch(m, pn, Button::MINUS, 12 * S) == Button::MINUS && m.full_minutes() == 10 && m.state() == TimerState::SET,
          "− takes it off, and never starts the timer");
    printf("ok   a tap on − or + does what a First or Last press does, moved cases included\n");
}

static void test_ring_geometry()
{
    RingGeometry g;
    CHECK(std::fabs(g.length() - (8 * 164 + 4 * 56 * M_PI / 2)) < 0.01, "path length %f", g.length());
    float x = 0;
    float y = 0;
    g.point_at(0, &x, &y);
    CHECK(std::fabs(x - 240) < 0.01f && std::fabs(y - 20) < 0.01f, "starts at 12 o'clock (240, 20), got (%f, %f)", x, y);
    g.point_at(g.length() / 4, &x, &y);
    CHECK(std::fabs(x - 460) < 0.01f && std::fabs(y - 240) < 0.01f, "a quarter round is 3 o'clock, got (%f, %f)", x, y);
    g.point_at(g.length() / 2, &x, &y);
    CHECK(std::fabs(x - 240) < 0.01f && std::fabs(y - 460) < 0.01f, "half way is 6 o'clock, got (%f, %f)", x, y);
    // locate is the inverse of point_at all the way round.
    for (int i = 0; i < 400; i++) {
        float t = g.length() * (i + 0.5f) / 400.0f;
        g.point_at(t, &x, &y);
        float d = 0;
        float tt = 0;
        bool ok = g.locate(x, y, &d, &tt);
        CHECK(ok && std::fabs(d) < 0.01f && std::fabs(tt - t) < 0.05f, "t %f: located at %f, distance %f", t, tt, d);
    }
    printf("ok   the ring path starts at 12 o'clock and runs clockwise\n");
}

static void test_ring_drawing()
{
    // A quarter left: the arc covers 12 to 3 o'clock, clockwise.
    Pic q = full_screen_ring(ring_style_normal(), 0.25f);
    CHECK(q.a(300, 20) > 220 && q.gray(300, 20) > 60, "right of 12 o'clock is white, alpha %d", q.a(300, 20));
    CHECK(q.a(460, 200) > 220 && q.gray(460, 200) > 60, "above 3 o'clock is white");
    CHECK(q.gray(460, 300) < 10 && q.a(460, 300) > 80 && q.a(460, 300) < 120, "below 3 o'clock only the dark track, alpha %d",
          q.a(460, 300));
    CHECK(q.gray(180, 20) < 10, "left of 12 o'clock is track, not white");
    CHECK(q.a(240, 240) == 0 && q.a(240, 60) == 0, "the middle stays clear");
    CHECK(q.a(240, 5) == 0, "nothing outside the ring");
    // Round ends: just past the end along the path is still partly white, well past it is not.
    CHECK(q.gray(460, 244) > 20, "a round end at 3 o'clock, gray %d", q.gray(460, 244));
    CHECK(q.gray(236, 20) > 20, "a round end at 12 o'clock, gray %d", q.gray(236, 20));

    Pic full = full_screen_ring(ring_style_normal(), 1.0f);
    CHECK(full.a(20, 240) > 220 && full.gray(20, 240) > 60, "a full ring is white at 9 o'clock");
    int peak = 0;
    for (int yy = 0; yy < 60; yy++) {
        peak = std::max(peak, full.a(240, yy));
    }
    // White at 90 % over the 40 % black track: 0.9 + 0.4 * 0.1 = 0.94 alpha, gray 255 * 0.9 / 0.94.
    CHECK(peak >= 238 && peak <= 242, "white at 90 %% over the track: peak alpha %d", peak);

    Pic none = full_screen_ring(ring_style_normal(), 0.0f);
    CHECK(none.gray(240, 20) < 10 && none.a(240, 20) > 80, "no time left: only the track");

    // Ringing: thicker, full white, with a glow past the edge.
    Pic ring = full_screen_ring(ring_style_ringing(), 1.0f);
    CHECK(ring.a(240, 12) == 255 && ring.a(240, 28) == 255, "ringing: 20 px of solid white across 10 to 30");
    CHECK(ring.a(240, 34) > 0 && ring.a(240, 34) < 200, "ringing: a soft glow inside the edge, alpha %d", ring.a(240, 34));
    CHECK(full.a(240, 34) == 0, "the normal ring has no glow there");

    // The 12 o'clock mark while running.
    RingStyle tick = ring_style_normal();
    tick.start_tick = true;
    Pic t = full_screen_ring(tick, 0.5f);
    CHECK(t.a(240, 8) > 150 && full.a(240, 8) == 0, "the mark reaches past the ring's outer edge, alpha %d", t.a(240, 8));
    printf("ok   the ring: white arc from 12 o'clock clockwise, round ends, track, ringing glow, start mark\n");
}

// The panel's visible edge in the top left corner (the vendor drawing's corner spline): for rows 0, 4,
// 8, ... the first visible x. The ring must stay inside it in every corner.
static const float VISIBLE_X[] = {95.4f, 53.5f, 42.4f, 34.8f, 28.8f, 23.9f, 19.8f, 16.5f, 13.6f, 11.1f, 9.1f, 7.3f,
                                  5.8f, 4.5f, 3.4f, 2.5f, 1.8f, 1.2f, 0.8f, 0.5f, 0.2f, 0.1f, 0.0f, 0.0f};

static void test_ring_stays_visible()
{
    RingStyle st = ring_style_ringing();
    st.glow_px = 0;  // the glow may fade into the hidden corner; the white ring itself may not
    Pic p = full_screen_ring(st, 1.0f);
    for (int i = 0; i < (int)(sizeof(VISIBLE_X) / sizeof(VISIBLE_X[0])); i++) {
        int row = 4 * i;
        for (int col = 0; col < SCREEN; col++) {
            // Mirrored into all four corners.
            int corners[4][2] = {{col, row}, {SCREEN - 1 - col, row}, {col, SCREEN - 1 - row}, {SCREEN - 1 - col, SCREEN - 1 - row}};
            for (auto &c : corners) {
                if ((p.a(c[0], c[1]) > 0) && (col + 0.5f < VISIBLE_X[i])) {
                    CHECK(false, "ring pixel at (%d, %d) is hidden by the round corner (visible from x %.1f)", c[0], c[1],
                          VISIBLE_X[i]);
                }
            }
        }
    }
    printf("ok   the thick ringing ring stays inside the visible corners\n");
}

static void test_ring_strips()
{
    // Drawing the four strips gives exactly the full screen drawing's pixels.
    RingStyle st = ring_style_ringing();
    Pic whole = full_screen_ring(st, 1.0f);
    long outside = 0;
    for (int y = 0; y < SCREEN; y++) {
        for (int x = 0; x < SCREEN; x++) {
            bool in_strip = false;
            for (int i = 0; i < RING_STRIPS; i++) {
                Rect r = ring_strip(i);
                in_strip |= (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h);
            }
            if (!in_strip && whole.a(x, y) > 0) {
                outside++;
            }
        }
    }
    CHECK(outside == 0, "%ld ring pixels fall outside the four strips", outside);
    for (int i = 0; i < RING_STRIPS; i++) {
        Rect r = ring_strip(i);
        Pic p(r.x, r.y, r.w, r.h, 32);
        draw_ring(p.cv, RingGeometry{}, ring_style_normal(), 0.6f);
        for (int row = 0; row < r.h; row++) {
            int first = p.span[2 * row];
            int end = p.span[2 * row + 1];
            for (int col = 0; col < r.w; col++) {
                if (p.alpha[(size_t)row * r.w + col] != 0) {
                    CHECK(col >= first && col < end, "strip %d row %d: pixel %d outside its span %d..%d", i, row, col, first, end);
                }
            }
        }
    }
    // Only the strips near the moving end are drawn again each second.
    RingGeometry g;
    RingStyle n = ring_style_normal();
    unsigned m = ring_strips_to_redraw(g, n, 0.20f, 0.199f);  // the end sits on the right side
    CHECK(m == 0x2u, "end on the right side: only strip 1, got 0x%x", m);
    m = ring_strips_to_redraw(g, n, 0.5f, 0.499f);            // 6 o'clock
    CHECK(m == 0x4u, "end at 6 o'clock: only the bottom strip, got 0x%x", m);
    m = ring_strips_to_redraw(g, n, 0.875f, 0.874f);          // the middle of the top left corner
    CHECK(m == 0x1u, "end in the middle of the top left corner: the top strip, got 0x%x", m);
    m = ring_strips_to_redraw(g, n, 0.8635f, 0.8634f);        // where that corner crosses y 52
    CHECK(m == 0x9u, "end where the top and left strips meet: both, got 0x%x", m);
    CHECK(ring_strips_to_redraw(g, n, 0.5f, 1.0f) == 0xFu, "back to full: every strip");
    CHECK(ring_strips_to_redraw(g, n, 0.5f, 0.3f) == 0xFu, "a big jump: every strip");
    printf("ok   the ring fits its four strips, spans hold every pixel, a tick redraws only the strips at the end\n");
}

// A synthetic 4 bpp glyph: a solid 10 x 20 bar standing on the baseline.
static uint8_t s_bar[100];

static bool fake_lookup(void *ctx, char c, GlyphBitmap *out)
{
    (void)ctx;
    if (c != '1') {
        return false;
    }
    out->adv_16 = 14 * 16;
    out->box_w = 10;
    out->box_h = 20;
    out->ofs_x = 2;
    out->ofs_y = 0;
    out->bits = s_bar;
    return true;
}

static void test_text_and_buttons()
{
    memset(s_bar, 0xFF, sizeof(s_bar));
    Pic p(0, 0, 80, 60, 32);
    std::vector<uint16_t> tmp(80);
    draw_text_with_shadow(p.cv, "11", fake_lookup, nullptr, 40, TextShadow{}, tmp.data());
    CHECK(text_width("11", fake_lookup, nullptr) == 28, "two 14 px advances");
    // Centered: the pen starts at (80 - 28) / 2 = 26, so the first bar covers x 28..37, y 20..39.
    CHECK(p.a(30, 30) == 32 && p.gray(30, 30) > 60, "the text is solid white, alpha %d gray %d", p.a(30, 30), p.gray(30, 30));
    CHECK(p.a(32, 42) > 4 && p.gray(32, 42) < 10, "a dark shadow just below, alpha %d", p.a(32, 42));
    CHECK(p.a(30, 10) < p.a(32, 42), "the shadow sits lower than it reaches up");
    CHECK(p.a(2, 2) == 0, "clear far from the text");

    // The buttons: the outlined play triangle, muted chevrons at the sides, − and + between, no circle.
    Pic btn(0, 0, BTN_PIC_W, BTN_PIC_H, 255);
    ButtonsGeom g = buttons_geom();
    ButtonsLook look;
    draw_buttons(btn.cv, g, look);
    int cy = BTN_PIC_H / 2;
    int mx = BTN_PIC_W / 2;
    int tip = mx - BTN_STEP - BTN_CHEV_W_PX / 2;
    CHECK(btn.a(mx - 35, cy) == 0, "no circle outline around the play button");
    CHECK(btn.a(mx + 13, cy) == 255 && btn.gray(mx + 13, cy) >= 62, "the play triangle's tip is full white");
    CHECK(btn.a(mx + 20, cy) < 40, "nothing right of the triangle");
    CHECK(btn.a(tip, cy) > 100 && btn.gray(tip, cy) > 37 && btn.gray(tip, cy) < 58, "the chevron is muted: gray %d",
          btn.gray(tip, cy));
    CHECK(btn.a(5, 5) == 0, "nothing in the corner");
    // − and +: full white strokes as thick as the triangle's, about its size, and nothing past them.
    int mn = (int)g.cx_minus;
    int pl = (int)g.cx_plus;
    CHECK(btn.a(mn, cy) == 255 && btn.gray(mn, cy) >= 62, "− is full white at its middle");
    CHECK(btn.a(mn - 10, cy) == 255 && btn.a(mn + 10, cy) == 255, "− spans 20 px and more");
    CHECK(btn.a(mn - 16, cy) < 60 && btn.a(mn + 16, cy) < 60, "− ends about 12 px out: %d %d", btn.a(mn - 16, cy),
          btn.a(mn + 16, cy));
    CHECK(btn.gray(mn, cy - 8) < 20 && btn.gray(mn, cy + 8) < 20, "− has no vertical stroke");
    CHECK(btn.a(pl, cy) == 255 && btn.a(pl - 10, cy) == 255 && btn.a(pl + 10, cy) == 255 && btn.a(pl, cy - 10) == 255 &&
              btn.a(pl, cy + 10) == 255,
          "+ has both strokes");
    CHECK(btn.gray(pl, cy - 10) >= 62 && btn.gray(pl + 10, cy) >= 62, "+ is full white");
    CHECK(btn.a(pl, cy - 16) < 60 && btn.a(pl, cy + 16) < 60, "+ ends about 12 px up and down");
    CHECK(btn.gray(pl + 8, cy - 8) < 20, "+ is empty between its arms");
    // Stroke weight: count the pixels over half white across each stroke.
    auto across_v = [&](int x, int y0, int y1) {
        int n = 0;
        for (int y = y0; y < y1; y++) {
            n += (btn.a(x, y) > 128 && btn.gray(x, y) > 32) ? 1 : 0;
        }
        return n;
    };
    auto across_h = [&](int y, int x0, int x1) {
        int n = 0;
        for (int x = x0; x < x1; x++) {
            n += (btn.a(x, y) > 128 && btn.gray(x, y) > 32) ? 1 : 0;
        }
        return n;
    };
    int w_minus = across_v(mn + 5, cy - 8, cy + 8);
    int w_plus = across_h(cy - 6, pl - 8, pl + 8);
    int w_play = across_h(cy - 5, mx - 14, mx - 4);  // the triangle's vertical left side
    CHECK(w_minus == w_play && w_plus == w_play && w_play >= 2 && w_play <= 4,
          "−, + and the play triangle share a stroke: %d, %d, %d px", w_minus, w_plus, w_play);
    Pic hid(0, 0, BTN_PIC_W, BTN_PIC_H, 255);
    look.show_sides = false;
    look.show_steps = false;
    draw_buttons(hid.cv, g, look);
    CHECK(hid.a(tip, cy) == 0, "hidden chevrons draw nothing");
    CHECK(hid.a(mn, cy) == 0 && hid.a(pl, cy) == 0, "hidden − and + draw nothing");
    CHECK(hid.a(mx + 13, cy) == 255, "while the play triangle stays");
    Pic ps(0, 0, BTN_PIC_W, BTN_PIC_H, 255);
    look.pause_icon = true;
    draw_buttons(ps.cv, g, look);
    CHECK(ps.a(mx - 35, cy) == 0, "running: no circle outline");
    CHECK(ps.a(mx + 13, cy) < 100, "running: no triangle tip");
    CHECK(ps.a(mx + 6, cy) == 255 && ps.gray(mx + 6, cy) >= 62 && ps.a(mx - 6, cy) == 255, "running: two bars");
    CHECK(ps.a(mx, cy) < 100, "with a gap between them");
    printf("ok   digits get a soft shadow below them, the buttons are thin strokes\n");
}

int main()
{
    test_steps_and_limits();
    test_set_and_start();
    test_pause_resume_and_first_restart();
    test_first_and_last_work_from_the_full_time();
    test_presses_snap_to_full_minutes();
    test_ring_fraction_and_rescale();
    test_ringing_and_again();
    test_holds_step_five_minutes();
    test_key_hold_events();
    test_layout();
    test_taps_and_text();
    test_buttons_show_on_touch();
    test_minus_plus_taps();
    test_ring_geometry();
    test_ring_drawing();
    test_ring_stays_visible();
    test_ring_strips();
    test_text_and_buttons();
    if (s_failures != 0) {
        printf("%d failure(s)\n", s_failures);
        return 1;
    }
    printf("all timer tests passed\n");
    return 0;
}
