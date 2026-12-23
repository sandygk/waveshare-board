// Orbit Duet's game logic (components/brookesia_app_orbit): the orbit and the flip, the notches and their
// reshuffle, the stages, scoring and the instant restart, both modes, the colors in the original's order and at
// its moments, the best scores and their saved line, and which areas a frame redraws.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <vector>
#include "orbit_colors.hpp"
#include "orbit_logic.hpp"
#include "orbit_save.hpp"
#include "orbit_sound.hpp"
#include "orbit_view.hpp"
#include "still_frame.hpp"
#include "orbit_death_reference.inc"

using namespace orbit;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static bool near(float a, float b, float tol)
{
    return std::fabs(a - b) <= tol;
}

static void run(Game &g, float seconds, float frame = 1.0f / 60)
{
    for (float t = 0; t < seconds - 1e-6f; t += frame) {
        g.step(frame);
    }
}

static void test_board_scale()
{
    CHECK(near(TRACK_OUTER * PX, 215, 0.01f), "outer edge at 215 px");
    CHECK(near(TRACK_INNER * PX, 133, 0.5f), "inner edge at about 133 px (%.1f)", TRACK_INNER * PX);
    CHECK(RING_OUTER_PX - RING_WIDTH_PX == 133, "the drawn ring's inner edge is 133 px");
    CHECK(near(BALL_R * PX, 9.5f, 0.05f), "ball radius about 9.5 px (%.2f)", BALL_R * PX);
    CHECK(near(LANE_OUTER * PX, 205, 0.6f) && near(LANE_INNER * PX, 142, 0.5f), "lanes at 205 and 142 px (%.1f, %.1f)",
          LANE_OUTER * PX, LANE_INNER * PX);
    CHECK(near(NOTCH_W * PX, 12.5f, 0.1f) && near(NOTCH_H * PX, 22, 0.1f), "notches about 12.5 x 22 px");
    printf("ok   orbit: the original's world units scaled to a 215 px ring\n");
}

static void test_orbit_and_flip_timing()
{
    Game g(7);
    g.start();
    // The game is turned a quarter turn from the original: the balls start at 3 and 9 o'clock.
    CHECK(near(g.ball_deg(0), 90, 0.01f) && near(g.ball_deg(1), 270, 0.01f), "the down ball at the right, the up ball at the left");
    int x, y, r;
    ball_px(g, 0, &x, &y, &r);
    CHECK((x == 240 + 205) && (y == 240), "down ball drawn at the right of the outer lane (%d, %d)", x, y);
    Game menu(7);
    menu.step(0.5f);
    CHECK(near(menu.ball_deg(0), 90, 0.01f) && near(menu.ball_deg(1), 270, 0.01f), "the menu holds them at 3 and 9 o'clock");
    run(g, 0.25f / 0.35f);  // a quarter lap
    ball_px(g, 0, &x, &y, &r);
    CHECK((std::abs(x - 240) < 3) && (y > 430), "clockwise: after a quarter lap the right ball is at the bottom (%d, %d)", x, y);
    Game h(7);
    h.start();
    run(h, 1.0f / 0.35f);
    CHECK(near(h.ball_deg(0), 90, 2.0f), "a lap takes 2.86 s (%.1f deg)", h.ball_deg(0));

    Game f(3);
    f.start();
    f.press();
    f.step(0.07f);
    CHECK(f.ball(0).state == BallState::TO_INNER && near(f.ball(0).v, 0.49f, 0.03f), "half way after 0.07 s (%.2f)", f.ball(0).v);
    CHECK(f.ball(1).state == BallState::TO_INNER, "both balls flip on one press");
    f.step(0.08f);  // 1/7 s and one step
    CHECK(f.ball(0).state == BallState::ON_INNER && f.ball(0).v == 1, "on the inner lane after 1/7 s");

    Game q(3);
    q.start();
    q.press();
    q.step(0.05f);
    q.press();  // during the flip: kept
    q.step(0.01f);
    q.press();  // a second one during the same flip: still one
    q.step(0.09f);
    CHECK(q.ball(0).state == BallState::TO_OUTER, "a press during a flip flips back as soon as it lands");
    run(q, 0.3f);
    CHECK(q.ball(0).state == BallState::ON_OUTER, "and only once: two presses during one flip are one flip back");

    Game m(3);
    m.press();
    run(m, 0.2f);
    CHECK(m.ball(0).state == BallState::ON_OUTER, "no flips on the menu");
    printf("ok   orbit: 0.35 turns a second clockwise, a 1/7 s flip, one press kept during a flip\n");
}

static void test_modes()
{
    Game s(1, Mode::SYMMETRIC);
    CHECK(s.ball(0).v == 0 && s.ball(1).v == 0, "symmetric: both on the outer lane");
    Game e(1, Mode::EQUIDISTANT);
    CHECK(e.ball(0).v == 0 && e.ball(1).v == 1, "equidistant: the up ball on the inner lane");
    e.start();
    e.press();
    run(e, 0.2f);
    CHECK(e.ball(0).v == 1 && e.ball(1).v == 0, "equidistant: a flip moves them opposite ways");
    Game t(1, Mode::SYMMETRIC);
    t.toggle_mode();
    CHECK(t.mode() == Mode::EQUIDISTANT && t.ball(1).state == BallState::TO_INNER, "the mode button moves the up ball in");
    run(t, 0.2f);
    CHECK(t.ball(1).v == 1 && t.ball(0).v == 0, "it lands on the inner lane");
    CHECK(t.take_save(), "a mode change is saved");
    t.toggle_mode();
    run(t, 0.2f);
    CHECK(t.mode() == Mode::SYMMETRIC && t.ball(1).v == 0, "and back out");
    t.start();
    t.toggle_mode();
    CHECK(t.mode() == Mode::SYMMETRIC, "the mode does not change while playing");
    printf("ok   orbit: Symmetric and Equidistant, the mode button moves the up ball\n");
}

static void test_collision_polar()
{
    // A ball at a notch's angle on each lane, against a notch at each position.
    CHECK(touches_notch(0, LANE_OUTER, BALL_R, NOTCH_DIST[(int)Pos::OUTER]), "outer ball meets an outer notch");
    CHECK(!touches_notch(0, LANE_OUTER, BALL_R, NOTCH_DIST[(int)Pos::INNER]), "outer ball misses an inner notch");
    CHECK(touches_notch(0, LANE_INNER, BALL_R, NOTCH_DIST[(int)Pos::INNER]), "inner ball meets an inner notch");
    CHECK(!touches_notch(0, LANE_INNER, BALL_R, NOTCH_DIST[(int)Pos::OUTER]), "inner ball misses an outer notch");
    CHECK(!touches_notch(0, LANE_OUTER, BALL_R, NOTCH_DIST[(int)Pos::CENTER]) &&
          !touches_notch(0, LANE_INNER, BALL_R, NOTCH_DIST[(int)Pos::CENTER]), "a center notch misses both lanes");
    float mid = (LANE_OUTER + LANE_INNER) / 2;
    CHECK(touches_notch(0, mid, BALL_R, NOTCH_DIST[(int)Pos::CENTER]), "a center notch hits a ball mid flip");
    CHECK(!touches_notch(0, LANE_OUTER, BALL_R, NOTCH_DIST[(int)Pos::ENTER]) &&
          !touches_notch(0, LANE_INNER, BALL_R, NOTCH_DIST[(int)Pos::EXIT]), "Enter and Exit are out of reach");
    // Sideways: the ball's edge and the notch's edge meet at 0.295 + 0.45 units across.
    float edge = std::asin((NOTCH_W / 2 + BALL_R) / LANE_OUTER) * 180 / PI;
    CHECK(touches_notch(edge - 0.2f, LANE_OUTER, BALL_R, NOTCH_DIST[(int)Pos::OUTER]), "just inside the side edge");
    CHECK(!touches_notch(edge + 0.2f, LANE_OUTER, BALL_R, NOTCH_DIST[(int)Pos::OUTER]), "just outside the side edge");
    CHECK(!touches_notch(-(edge + 0.2f), LANE_OUTER, BALL_R, NOTCH_DIST[(int)Pos::OUTER]), "and on the other side");
    // A ball shrunk to nothing is a point (a burst ball does not hit at all: HIT_MIN_SCALE).
    CHECK(touches_notch(0, LANE_OUTER, 0, NOTCH_DIST[(int)Pos::OUTER]) && !touches_notch(3, LANE_OUTER, 0, NOTCH_DIST[(int)Pos::OUTER]),
          "a burst ball is a point");
    // The pass zone spans the track and reaches about 7 degrees each side on the outer lane.
    CHECK(in_pass_zone(0, LANE_OUTER, BALL_R) && in_pass_zone(0, LANE_INNER, BALL_R), "pass zone covers both lanes");
    CHECK(!in_pass_zone(-12, LANE_OUTER, BALL_R) && !in_pass_zone(14, LANE_INNER, BALL_R), "and is left a few degrees on");
    printf("ok   orbit: collisions in polar terms (lane, angle to the notch, notch position)\n");
}

static void test_first_notch_and_reshuffle()
{
    {
        // Only the balls are turned a quarter turn: a new run keeps the notches
        // unrotated (the first one at the top) while the balls rest at 3 and 9 o'clock.
        Game g(3);
        g.start();
        CHECK(near(g.notch_deg(0), 180, 0.01f) && near(g.ball_deg(0), 90, 0.01f) && near(g.ball_deg(1), 270, 0.01f),
              "a new run: the first notch at the top, the balls at 3 and 9 o'clock");
        run(g, 3.0f);
        g.start();
        CHECK(near(g.notch_deg(0), 180, 0.01f), "a second run starts unrotated too (%.2f)", g.notch_deg(0));
    }
    std::set<int> lanes;
    for (uint32_t seed = 1; seed < 60; seed++) {
        Game g(seed);
        g.start();
        CHECK(g.notch(0).on && g.notch(0).pos == Pos::ENTER && near(g.notch_deg(0), 180, 0.01f),
              "stage 0: one notch at Enter, at the top where the original put it");
        // The up ball starts a quarter turn before it (at 9 o'clock), reaches it and leaves its pass zone going
        // clockwise: the notch takes a lane.
        run(g, 0.25f / 0.35f + 0.15f);
        CHECK(g.notch(0).pos != Pos::ENTER && g.notch(0).pos != Pos::EXIT, "after the first pass it takes a lane");
        CHECK(g.introduced() == 1 && g.score() == 0, "passing an Enter notch scores nothing");
        lanes.insert((int)g.notch(0).pos);
    }
    CHECK(lanes.size() == 3, "the lanes are random: Inner, Center and Outer all came up");
    // It slides at 8 units a second: Enter to Inner takes 0.17 s.
    Game g(5);
    g.set_no_hits(true);
    g.start();
    while (g.notch(0).pos == Pos::ENTER) {
        g.step(1.0f / 240);
    }
    float from = g.notch(0).dist;
    g.step(0.05f);
    CHECK(near(g.notch(0).dist - from, 0.4f, 0.02f), "notches slide 8 units a second (%.3f in 0.05 s)", g.notch(0).dist - from);
    printf("ok   orbit: a notch reshuffles to a random lane after each pass and slides there\n");
}

static void test_stages_and_scoring()
{
    Game g(11);
    g.set_no_hits(true);
    g.start();
    int last_level = 0;
    int counts[LEVEL_COUNT] = {};
    float speeds[LEVEL_COUNT] = {};
    uint32_t serial = g.palette_serial();
    int groups[LEVEL_COUNT] = {};
    counts[0] = 1;  // the lap the start made (checked in test_first_notch_and_reshuffle)
    speeds[0] = g.notch_turns_per_s();
    groups[0] = g.palette_group();
    int prev_score = 0;
    bool steps_of_one = true;
    bool laps_on_time = true;
    for (int i = 0; (i < 60 * 60 * 15) && (g.introduced() < 320); i++) {
        g.step(1.0f / 60);
        if (g.score() != prev_score) {
            steps_of_one = steps_of_one && (g.score() == prev_score + 1);
            prev_score = g.score();
        }
        if (g.palette_serial() != serial) {
            serial = g.palette_serial();
            int n = 0;
            for (int k = 0; k < MAX_NOTCHES; k++) {
                n += g.notch(k).on && (g.notch(k).pos == Pos::ENTER) ? 1 : 0;
            }
            int lv = g.level();
            counts[lv] = n;
            speeds[lv] = g.notch_turns_per_s();
            groups[lv] = g.palette_group();
            laps_on_time = laps_on_time && (lv >= last_level);
            last_level = lv;
        }
    }
    CHECK(g.level() == LEVEL_COUNT - 1, "played through every stage (stage %d, introduced %d)", g.level(), g.introduced());
    for (int lv = 0; lv < LEVEL_COUNT; lv++) {
        CHECK(counts[lv] == LEVELS[lv].count, "stage %d starts %d notches (saw %d)", lv, LEVELS[lv].count, counts[lv]);
        CHECK(speeds[lv] == LEVELS[lv].speed, "stage %d turns its notches at %.2f", lv, LEVELS[lv].speed);
        CHECK(groups[lv] == lv, "stage %d takes its colors from group %d (got %d)", lv, lv, groups[lv]);
    }
    CHECK(steps_of_one, "the score goes up 1 at a time, one per notch passed");
    CHECK(laps_on_time, "stages only go forward");
    CHECK(g.score() > 280 && g.score() <= g.introduced(), "every introduced notch is passed once for a point (score %d, introduced %d)",
          g.score(), g.introduced());
    CHECK(g.hits() == 0, "no hits with hits off");

    // The stage starts when the introduced count reaches its number, and the next lap waits for the last notch.
    Game s(2);
    s.set_no_hits(true);
    s.start();
    while (s.introduced() < 3) {
        s.step(1.0f / 240);
    }
    CHECK(s.level() == 1 && s.score() == 2, "the third notch introduced ends stage 0 (score %d)", s.score());
    int on = 0;
    for (int k = 0; k < MAX_NOTCHES; k++) {
        on += s.notch(k).on ? 1 : 0;
    }
    CHECK(on == 1 && s.notch(0).level_ended, "the old lap's notch stays for one more pass");
    while (s.laps() < 2) {
        s.step(1.0f / 240);
    }
    CHECK(s.score() == 3, "it scores on that pass and leaves; then stage 1's lap starts (score %d)", s.score());
    printf("ok   orbit: the 7 stage table, +1 per notch, laps wait for the last notch out\n");
}

// The first hit of a game with no flips: the game, stepped at 60 fps until it happens.
static void play_to_hit(Game &g, int *score_before = nullptr)
{
    g.start();
    for (int i = 0; (i < 60 * 120) && (g.hits() == 0); i++) {
        if (score_before) {
            *score_before = g.score();
        }
        g.step(1.0f / 60);
    }
}

static void test_hit_restarts()
{
    Game g(4);
    int score_before = -1;
    play_to_hit(g, &score_before);
    CHECK(g.hits() == 1, "a game with no flips ends on a notch");
    CHECK(g.screen() == Screen::GAME && g.score() == 0 && g.level() == 0, "the game restarts at once at 0");
    CHECK(g.palette_group() == 0, "with a new stage 0 color");
    CHECK(g.scores().last[0] == score_before && g.scores().last[1] == NO_SCORE, "the last score is kept (%d)",
          g.scores().last[0]);
    int burst = g.burst(0).on() ? 0 : 1;
    CHECK(g.burst(burst).on() && g.ball(burst).scale == 0, "the ball that hit bursts into drops and is gone");
    CHECK(!g.burst(1 - burst).on() && g.ball(1 - burst).scale == 1, "the other ball does not");
    CHECK(g.shaking() && g.dying(), "the screen shakes");
    float deg = g.ball_deg(burst);
    run(g, 0.2f);
    CHECK(!g.shaking() && g.shake_x() == 0 && g.shake_y() == 0, "for 0.1 s");
    CHECK(g.ball_deg(burst) != deg, "the balls never stop");
    run(g, 0.2f);
    CHECK(g.ball(burst).scale == 0, "the ball stays gone until its first drop lands (0.47 s)");
    run(g, 0.15f);
    CHECK(g.ball(burst).scale > death::REGROW_FROM - 0.01f && g.ball(burst).scale < 1, "then regrows from 10 %% (%.2f)",
          g.ball(burst).scale);
    run(g, 0.2f);
    CHECK(!g.dying() && g.ball(burst).scale == 1, "whole once the last drop lands, %.3f s after the hit", death::LENGTH_S);
    CHECK(near(death::LENGTH_S, 0.694f, 0.001f), "the death lasts 0.694 s");
    printf("ok   orbit: a hit bursts the ball into 15 drops, shakes 0.1 s, restarts at 0 at once, the balls ride on\n");
}

// The tuned death against the tuner page's own code (orbit_death_reference.inc, made by orbit_death_reference.js
// from the page and settings.json): the settings, the drops at the end of every frame for three seeded hits with
// uneven frame lengths, the ball's size, the camera shake's offsets, and the edge test on its own.
static void test_death_matches_page()
{
    const RefSettings &p = REF_SETTINGS;
    CHECK(p.count == death::DROPS && p.sp_lo == death::SPEED_MIN && p.sp_hi == death::SPEED_MAX &&
          p.damping == death::DAMPING && p.rad_lo == death::RAD_MIN && p.rad_hi == death::RAD_MAX &&
          p.spread == death::SPREAD && p.stagger == death::STAGGER && p.back == death::BACK && p.ease == death::EASE &&
          p.bounce == death::EDGE_BOUNCE && p.regrow == death::REGROW_FROM && p.fade == death::FADE && p.band == 0,
          "the burst's numbers are Sandy's saved settings");
    CHECK(p.cam_on && p.cam_px == death::CAM_PX && p.cam_dur == death::CAM_S && p.cam_rate == death::CAM_RATE &&
          p.cam_decay == death::CAM_DECAY && p.others_on == 0, "the camera shake's too, every other extra off");
    float worst = 0;
    bool flags = true;
    bool scale = true;
    bool cam = true;
    int frames = 0;
    for (const RefRun &r : REF_RUNS) {
        PageRng rng(r.seed);
        Burst b;
        b.start(r.x, r.y, rng);
        CamShake c;
        c.start();
        double th = r.th0;
        for (int k = 0; k < r.frames; k++) {
            const RefFrame &f = r.f[k];
            // The ball where the page has it at the frame's end (clockwise at 0.35 turns a second).
            float dt = f.dt;
            for (float left = dt; left > 1e-6f; left -= std::min(left, death::TICK_S)) {
                th += 0.35 * 2 * M_PI * std::min(left, death::TICK_S);
            }
            float bx = (float)(240 + r.lane_r * std::sin(th));
            float by = (float)(240 - r.lane_r * std::cos(th));
            for (float left = dt; left > 1e-6f;) {
                float h = std::min(left, death::TICK_S);
                b.tick(h, bx, by);
                c.tick(h);
                left -= h;
            }
            frames++;
            flags = flags && (b.on() == (f.on != 0));
            scale = scale && near(b.on() ? b.ball_scale() : 1.0f, f.scale, 1e-4f);
            cam = cam && (c.x() == f.ox) && (c.y() == f.oy) && (c.on() == (f.shaking != 0));
            for (int i = 0; i < death::DROPS; i++) {
                flags = flags && (b.shown(i) == (f.d[i].shown != 0));
                if (f.d[i].shown && b.shown(i)) {
                    worst = std::max(worst, std::hypot(b.drop(i).x - f.d[i].x, b.drop(i).y - f.d[i].y));
                    worst = std::max(worst, std::fabs(b.opacity(i) - f.d[i].a) * 100);
                }
            }
        }
    }
    CHECK(worst < 0.02f, "every drop where the page has it, within %.4f px (and its opacity)", worst);
    CHECK(flags, "the same drops drawn and landed in every frame, the burst over when the page's is");
    CHECK(scale, "the ball's size as the page has it");
    CHECK(cam, "the camera shake's offsets as the page has them, frame by frame");
    float clamp_worst = 0;
    for (const RefClamp &c : REF_CLAMPS) {
        Drop d;
        d.x = c.x;
        d.y = c.y;
        d.vx = c.vx;
        d.vy = c.vy;
        d.rad = c.rad;
        screen_clamp(d, death::EDGE_BOUNCE);
        clamp_worst = std::max({clamp_worst, std::hypot(d.x - c.ox, d.y - c.oy), std::hypot(d.vx - c.ovx, d.vy - c.ovy) / 100});
    }
    CHECK(clamp_worst < 0.001f, "the screen edge test and rebound as the page's, corners included (%.5f)", clamp_worst);
    printf("ok   orbit: the death matches the tuner page (%d frames, %.4f px at most)\n", frames, worst);
}

// The camera shake by its formula: a new offset every 1/30 s, x alternating in sign and 60 to 100 % of the size,
// y within the size, the size fading from 3 px to nothing over 0.1 s, then still.
static void test_shake_formula()
{
    CamShake c;
    c.start();
    double t = 0;
    int changes = 0;
    int last_step = -1;
    bool ok = true;
    int prev_x = 99, prev_y = 99;
    for (int i = 0; i < 40; i++) {
        float h = 1.0f / 240;
        c.tick(h);
        t += h;
        if (t >= death::CAM_S) {
            ok = ok && !c.on() && c.x() == 0 && c.y() == 0;
            continue;
        }
        int step = (int)std::floor(t * death::CAM_RATE);
        double amp = death::CAM_PX * (1 - death::CAM_DECAY * t / death::CAM_S);
        if (step != last_step) {
            last_step = step;
            changes++;
            int sgn = (step % 2) ? -1 : 1;
            ok = ok && (c.x() * sgn >= 0) && (std::abs(c.x()) <= std::lround(amp) + 0) && (std::abs(c.y()) <= std::lround(amp));
            ok = ok && (std::abs(c.x()) >= std::floor(0.6 * amp + 0.5) - 0);
        } else {
            ok = ok && (c.x() == prev_x) && (c.y() == prev_y);
        }
        prev_x = c.x();
        prev_y = c.y();
    }
    CHECK(ok, "offsets follow the formula, steady between changes, nothing after 0.1 s");
    CHECK(changes == 3, "3 offsets in 0.1 s at 30 a second (%d)", changes);
    CHECK(js_round(2.5) == 3 && js_round(-2.5) == -2 && js_round(-2.6) == -3, "whole pixels rounded as the page does");
    printf("ok   orbit: the camera shake's offsets follow the formula\n");
}

// How a shake frame is drawn and sent (plan_shake_step, shake_window), and the moved picture with its black strip
// (still_frame.hpp shifted_rows, send_still_rects).
static void test_shake_frames()
{
    ShakeStep a = plan_shake_step(false, false, 2, -1, 0, 0);
    CHECK(a.render_all && a.push_all, "the first shake frame draws and sends the whole screen");
    ShakeStep b = plan_shake_step(true, false, 2, -1, 2, -1);
    CHECK(!b.render_all && !b.push_all, "an unchanged offset draws and sends only the redraw areas");
    ShakeStep c = plan_shake_step(true, false, -2, 0, 2, -1);
    CHECK(!c.render_all && c.push_all, "a new offset sends the whole screen, drawing only what changed");
    ShakeStep d = plan_shake_step(true, true, -2, 0, -2, 0);
    CHECK(d.render_all && d.push_all, "a color change draws and sends everything");
    ShakeStep e = plan_shake_step(true, false, 0, 0, 1, 1);
    CHECK(e.push_all, "the frame after the shake puts the picture back whole");
    Area w;
    Area in;
    in.x1 = 101;
    in.y1 = 50;
    in.x2 = 110;
    in.y2 = 60;
    CHECK(shake_window(in, 3, -1, &w) && w.x1 == 104 && w.y1 == 48 && w.x2 == 113 && w.y2 == 59,
          "a redraw area moves with the offset and widens to even edges (%d,%d %d,%d)", w.x1, w.y1, w.x2, w.y2);
    in.x1 = 470;
    in.x2 = 479;
    CHECK(shake_window(in, 3, 0, &w) && w.x2 == 479 && w.x1 == 472, "and is cut to the screen");
    in.x1 = 478;
    CHECK(!shake_window(in, 3, 0, &w), "an area moved off the screen sends nothing");

    // The moved picture: a 16 x 10 picture, each pixel holding its own place.
    const int W = 16, H = 10;
    uint16_t src[W * H];
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            src[y * W + x] = (uint16_t)(1 + y * W + x);
        }
    }
    bool right = true;
    int black = 0;
    for (int ox = -3; ox <= 3; ox++) {
        for (int oy = -3; oy <= 3; oy++) {
            uint16_t dst[W * H];
            esp_brookesia::apps::video::shifted_rows(dst, src, W, H, 0, W, 0, H, ox, oy);
            for (int y = 0; y < H; y++) {
                for (int x = 0; x < W; x++) {
                    int sx = x - ox, sy = y - oy;
                    bool on = (sx >= 0) && (sx < W) && (sy >= 0) && (sy < H);
                    uint16_t want = on ? src[sy * W + sx] : 0;
                    right = right && (dst[y * W + x] == want);
                    black += !on;
                }
            }
        }
    }
    CHECK(right, "the screen's (x, y) shows the picture's (x - ox, y - oy), black where that is off the picture");
    uint16_t win[6 * 4];
    esp_brookesia::apps::video::shifted_rows(win, src, W, H, 4, 6, 2, 4, 2, -1);
    bool win_ok = true;
    for (int r = 0; r < 4; r++) {
        for (int i = 0; i < 6; i++) {
            win_ok = win_ok && (win[r * 6 + i] == src[(2 + r + 1) * W + (4 + i - 2)]);
        }
    }
    CHECK(win_ok && black > 0, "a window of the moved picture");
    uint16_t edge[3 * 2];
    esp_brookesia::apps::video::shifted_rows(edge, src, W, H, 0, 3, 0, 2, 2, 1);
    CHECK(edge[0] == 0 && edge[1] == 0 && edge[2] == 0 && edge[3] == 0 && edge[4] == 0 && edge[5] == src[0],
          "the uncovered strips at the top and the left are black");
    // send_still_rects: every row of every window once, in even pieces that fit the strip, the panel taken once.
    struct Ops {
        int takes = 0, gives = 0, rows = 0, pieces = 0;
        bool odd = false, holds_ok = true, held = false;
        std::vector<int> seen;
        bool take_panel() { takes++; return true; }
        bool blit(const esp_brookesia::apps::video::StillRect &r, int y, int n)
        {
            pieces++;
            rows += n;
            odd = odd || (n % 2) || (y % 2);
            int w = r.x2 - r.x1 + 1;
            holds_ok = holds_ok && (w * n <= 480 * 24);
            return true;
        }
        void hold_redraws(bool h) { held = h; }
        void give_panel() { gives++; holds_ok = holds_ok && held; }
    } ops;
    esp_brookesia::apps::video::StillRect rects[2] = {{0, 0, 479, 479}, {104, 48, 113, 59}};
    bool sent = esp_brookesia::apps::video::send_still_rects(ops, rects, 2, 480 * 24);
    CHECK(sent && ops.takes == 1 && ops.gives == 1 && ops.rows == 480 + 12 && !ops.odd && ops.holds_ok,
          "the windows go out whole, in even pieces that fit the strip, with LVGL's redraws held (%d rows)", ops.rows);
    printf("ok   orbit: the shake frame plan, the moved picture and its black strip\n");
}

// Sandy saw drops end up in the wrong place after a key press during the death. Every way out of a death without
// a burst ends it cleanly: the app closing (to_menu without a burst), the screen going off, a pause (end_death)
// leave no drop and the ball whole on its lane; a flip (Last) during the death keeps it going and every drop still
// lands on the ball. First, which kills both balls on its way to the menu, has its own test (test_menu_death).
static void test_keys_during_death()
{
    const float moments[] = {0.0f, 0.05f, 0.2f, 0.4f, 0.55f, 0.68f};
    bool menu_clean = true;
    bool redraws = true;
    for (float m : moments) {
        Game g(4);
        play_to_hit(g);
        run(g, m);
        Snapshot before = snapshot(g);
        uint32_t bursts = g.bursts();
        g.to_menu(false);
        bool clean = (g.bursts() == bursts) && !g.dying() && !g.burst(0).on() && !g.burst(1).on() && g.shake_x() == 0 && g.shake_y() == 0;
        clean = clean && g.ball(0).scale == 1 && g.ball(1).scale == 1;
        clean = clean && (g.ball(0).state == BallState::ON_OUTER) && (g.ball(0).v == 0);
        Snapshot after = snapshot(g);
        for (int i = 0; i < 2; i++) {
            for (int k = 0; k < death::DROPS; k++) {
                clean = clean && after.drop[i][k].empty();
            }
        }
        run(g, 1.0f);
        Snapshot later = snapshot(g);
        for (int i = 0; i < 2; i++) {
            for (int k = 0; k < death::DROPS; k++) {
                clean = clean && later.drop[i][k].empty();
            }
        }
        menu_clean = menu_clean && clean;
        redraws = redraws && plan_redraw(before, after).full;
    }
    CHECK(menu_clean, "closing during the death: the menu shows no drop, ever, and both balls whole on their lanes");
    CHECK(redraws, "and the whole screen is drawn again, so no old drop stays on it");
    Game o(4);
    play_to_hit(o);
    run(o, 0.3f);
    uint32_t o_bursts = o.bursts();
    CHECK(o.end_run_if_screen_off(true) && !o.dying() && o.ball(0).scale == 1 && o.ball(1).scale == 1 &&
          o.bursts() == o_bursts, "the screen going off during the death ends it cleanly, with no burst");
    Game p(4);
    play_to_hit(p);
    run(p, 0.5f);
    p.end_death();
    CHECK(!p.dying() && p.ball(0).scale == 1 && p.ball(1).scale == 1 && p.screen() == Screen::GAME,
          "a pause (end_death) ends it cleanly and the run goes on");
    // Flips during the death: each returning drop is on its way to where the ball is now (mid flip or on its new
    // lane), so all land on it; nothing is drawn once it is whole.
    bool landed = true;
    float worst = 0;
    for (float m : moments) {
        Game f(4);
        play_to_hit(f);
        int b = f.burst(0).on() ? 0 : 1;
        run(f, m);
        f.press();
        for (int i = 0; (i < 120) && f.burst(b).on(); i++) {
            f.step(1.0f / 60);
            if (i == 10) {
                f.press();
            }
            float bx, by;
            f.ball_screen(b, &bx, &by);
            for (int k = 0; k < death::DROPS; k++) {
                const Drop &d = f.burst(b).drop(k);
                if (f.burst(b).shown(k) && d.u > 0) {
                    float e = d.u * d.u;  // EASE 2
                    worst = std::max(worst, std::hypot(d.x - (d.sx + (bx - d.sx) * e), d.y - (d.sy + (by - d.sy) * e)));
                }
            }
        }
        Snapshot s = snapshot(f);
        bool none = true;
        for (int k = 0; k < death::DROPS; k++) {
            none = none && s.drop[b][k].empty();
        }
        landed = landed && !f.burst(b).on() && f.ball(b).scale == 1 && none;
    }
    CHECK(landed && worst < 0.01f, "flips during the death: every drop heads for the ball where it is and lands on it, the ball ends whole (%.4f px)", worst);
    // A hit while the burst still plays starts a new one: no drop of the old one is left.
    Game h(4);
    h.start();
    int hits = 0;
    bool fresh = true;
    for (int i = 0; (i < 60 * 600) && (hits < 6); i++) {
        h.step(1.0f / 60);
        if (h.hits() != hits) {
            hits = h.hits();
            int b = h.burst(0).on() && h.burst(0).t() < 0.02f ? 0 : 1;
            fresh = fresh && h.burst(b).t() < 0.02f;
        }
    }
    CHECK(fresh, "every hit starts its own burst from the hit (%d hits)", hits);
    printf("ok   orbit: a key, a pause or the screen going off during the death leaves no stray drop\n");
}

// The menu's death (First in a game): both balls burst where they are as a hit does, the drops fly out, rebound
// off the screen's edge and come back to each ball's menu place (9 and 3 o'clock on the menu ring), where it
// regrows; one shake and one death sound for the two; the menu shows from the first frame with the drops over it.
// Start during it ends it with the balls whole in place and no drop left; so do a pause and the screen going off.
struct MenuDeathRun {
    bool both = false;        // both balls burst at the press, from where they were in the game
    bool one_effect = false;  // one death sound and one shake started
    int shake_starts = 0;     // shakes started after the press (0 wanted)
    bool shake_short = false; // the shake over within 0.1 s
    float worst = 0;          // px off the path to the ball's menu place
    bool inside = true;       // every drop on the screen
    bool landed = false;      // both balls whole at their menu places, no drop left
    float length = 0;         // s until the death is over
    int worst_areas = 0;
    long worst_px = 0;
    bool menu_first = false;  // the press's frame redraws the whole screen as the menu
    bool small = true;        // the other frames redraw only what moved
};

static MenuDeathRun menu_death(Game &g, bool mode_press)
{
    MenuDeathRun r;
    float gx[2], gy[2];
    for (int i = 0; i < 2; i++) {
        g.ball_screen(i, &gx[i], &gy[i]);
    }
    bool was_on[2] = {g.burst(0).on(), g.burst(1).on()};
    uint32_t bursts = g.bursts();
    Snapshot p = snapshot(g);
    g.to_menu();
    r.one_effect = (g.bursts() == bursts + 1) && g.shaking();
    r.both = (g.screen() == Screen::MENU) && g.burst(0).on() && g.burst(1).on();
    for (int i = 0; i < 2; i++) {
        if (was_on[i]) {
            continue;
        }
        r.both = r.both && (g.ball(i).scale == 0) && (g.burst(i).t() == 0);
        for (int k = 0; k < death::DROPS; k++) {
            const Drop &d = g.burst(i).drop(k);
            r.both = r.both && (d.x == gx[i]) && (d.y == gy[i]) && near(d.back, death::SPREAD + k * death::STAGGER, 1e-5f) &&
                     (d.rad >= death::RAD_MIN) && (d.rad <= death::RAD_MAX);
            float sp = std::hypot(d.vx, d.vy);
            r.both = r.both && (sp >= death::SPEED_MIN - 0.01f) && (sp <= death::SPEED_MAX + 0.01f);
        }
    }
    bool shaking = g.shaking();
    float t = 0;
    for (int f = 0; (f < 240) && g.dying(); f++) {
        if (mode_press && (f == 6)) {
            g.toggle_mode();
        }
        g.step(1.0f / 60);
        t += 1.0f / 60;
        if (g.shaking() && !shaking) {
            r.shake_starts++;
        }
        shaking = g.shaking();
        if (!g.shaking() && (t <= death::CAM_S + 1.0f / 60) ) {
            r.shake_short = true;
        }
        Snapshot n = snapshot(g);
        Redraw rd = plan_redraw(p, n);
        if (f == 0) {
            r.menu_first = rd.full;
        } else if (!rd.full) {
            long px = 0;
            for (int k = 0; k < rd.count; k++) {
                px += area_px(rd.areas[k]);
            }
            r.worst_areas = std::max(r.worst_areas, rd.count);
            r.worst_px = std::max(r.worst_px, px);
        } else if (!(mode_press && (f == 6))) {
            r.small = false;
        }
        p = n;
        for (int i = 0; i < 2; i++) {
            float bx, by;
            g.ball_screen(i, &bx, &by);
            for (int k = 0; k < death::DROPS; k++) {
                const Drop &d = g.burst(i).drop(k);
                if (!g.burst(i).shown(k)) {
                    continue;
                }
                r.inside = r.inside && (d.x >= d.rad - 0.01f) && (d.x <= 480 - d.rad + 0.01f) && (d.y >= d.rad - 0.01f) &&
                           (d.y <= 480 - d.rad + 0.01f);
                if (d.u > 0) {
                    float e = d.u * d.u;  // EASE 2
                    r.worst = std::max(r.worst, std::hypot(d.x - (d.sx + (bx - d.sx) * e), d.y - (d.sy + (by - d.sy) * e)));
                }
            }
        }
    }
    r.length = t;
    Snapshot s = snapshot(g);
    r.landed = !g.dying() && (g.ball(0).scale == 1) && (g.ball(1).scale == 1) && (g.screen() == Screen::MENU);
    for (int i = 0; i < 2; i++) {
        for (int k = 0; k < death::DROPS; k++) {
            r.landed = r.landed && s.drop[i][k].empty();
        }
    }
    // The menu places: 3 o'clock for ball 0 on the outer lane, 9 o'clock for ball 1 on its mode's lane.
    float x0, y0, x1, y1;
    g.ball_screen(0, &x0, &y0);
    g.ball_screen(1, &x1, &y1);
    float r1 = ((g.mode() == Mode::SYMMETRIC) ? LANE_OUTER : LANE_INNER) * PX;
    r.landed = r.landed && near(x0, 240 + LANE_OUTER * PX, 0.01f) && near(y0, 240, 0.01f) && near(x1, 240 - r1, 0.01f) &&
               near(y1, 240, 0.01f);
    return r;
}

static void test_menu_death()
{
    // From a run in play (no hit going): both balls die and land at their menu places.
    int worst_areas = 0;
    long worst_px = 0;
    float worst = 0;
    for (Mode m : {Mode::SYMMETRIC, Mode::EQUIDISTANT}) {
        for (bool mode_press : {false, true}) {
            Game g(11, m);
            g.set_no_hits(true);
            g.start();
            run(g, 1.3f);
            g.press();
            run(g, 0.05f);  // the balls mid flip, away from their menu places
            MenuDeathRun r = menu_death(g, mode_press);
            const char *name = (m == Mode::SYMMETRIC) ? "Symmetric" : "Equidistant";
            CHECK(r.both, "%s: First bursts both balls where they were, as a hit does (the tuned drops)", name);
            CHECK(r.one_effect && r.shake_starts == 0 && r.shake_short, "%s: one death sound and one 0.1 s shake for the two", name);
            CHECK(r.inside, "%s: the drops stay on the screen (they rebound off its edge)", name);
            CHECK(r.worst < 0.01f, "%s%s: every returning drop heads for its ball's menu place (%.4f px)", name,
                  mode_press ? ", Mode pressed" : "", r.worst);
            CHECK(r.landed && near(r.length, death::LENGTH_S, 1.0f / 60 + 0.001f),
                  "%s: the drops land and the balls are whole at 3 and 9 o'clock on the menu after %.3f s", name, r.length);
            CHECK(r.menu_first && r.small, "%s: the menu is drawn whole at once, then only the drops and balls redraw", name);
            CHECK(r.worst_areas <= MAX_DRAWN_AREAS, "never more areas than LVGL keeps (%d)", r.worst_areas);
            worst_areas = std::max(worst_areas, r.worst_areas);
            worst_px = std::max(worst_px, r.worst_px);
            worst = std::max(worst, r.worst);
        }
    }
    CHECK(worst_px < 480 * 480 / 4, "the two bursts redraw a small part of the screen (%ld px at most)", worst_px);
    // First during a hit's death: the ball already bursting keeps its burst (its drops now head to its menu
    // place), the other bursts; still one more sound and one shake, and nothing is left at the end.
    const float moments[] = {0.0f, 0.05f, 0.2f, 0.4f, 0.55f, 0.68f};
    bool during_hit = true;
    for (float mo : moments) {
        Game g(4);
        play_to_hit(g);
        run(g, mo);
        MenuDeathRun r = menu_death(g, false);
        during_hit = during_hit && r.one_effect && r.shake_starts == 0 && r.inside && r.worst < 0.01f && r.landed &&
                     r.menu_first;
    }
    CHECK(during_hit, "First during a hit's death: both balls end whole at their menu places, no drop left");
    // Start during the menu's death: the run begins with both balls whole where they are, no drop, no shake.
    bool start_clean = true;
    for (float mo : {0.0f, 0.02f, 0.05f, 0.2f, 0.4f, 0.6f, 0.68f}) {
        Game g(11);
        g.set_no_hits(true);
        g.start();
        run(g, 1.0f);
        g.to_menu();
        run(g, mo);
        int bx[2], by[2], br[2];
        for (int i = 0; i < 2; i++) {
            ball_px(g, i, &bx[i], &by[i], &br[i]);
        }
        uint32_t bursts = g.bursts();
        Snapshot before = snapshot(g);
        g.start();
        bool ok = (g.screen() == Screen::GAME) && !g.dying() && !g.shaking() && g.shake_x() == 0 && g.shake_y() == 0 &&
                  g.bursts() == bursts && plan_redraw(before, snapshot(g)).full;
        for (int i = 0; i < 2; i++) {
            int x, y, r;
            ball_px(g, i, &x, &y, &r);
            ok = ok && (x == bx[i]) && (y == by[i]) && (g.ball(i).scale == 1) && (r == (int)std::lround(BALL_R * PX));
        }
        for (int f = 0; f < 60; f++) {
            Snapshot s = snapshot(g);
            for (int i = 0; i < 2; i++) {
                for (int k = 0; k < death::DROPS; k++) {
                    ok = ok && s.drop[i][k].empty();
                }
            }
            ok = ok && !g.dying();
            g.step(1.0f / 60);
        }
        start_clean = start_clean && ok;
    }
    CHECK(start_clean, "Start during the menu's death: the balls whole in place, no stray drop, no shake");
    // A pause (end_death) and the screen going off on the menu: the menu's death ends, nothing is left.
    Game p(11);
    p.set_no_hits(true);
    p.start();
    run(p, 1.0f);
    p.to_menu();
    run(p, 0.3f);
    p.end_death();
    CHECK(!p.dying() && p.ball(0).scale == 1 && p.ball(1).scale == 1 && p.screen() == Screen::MENU,
          "a pause during the menu's death ends it cleanly");
    CHECK(!p.end_run_if_screen_off(true), "the screen going off on the menu changes nothing");
    printf("ok   orbit: First bursts both balls back to their menu places, one shake and sound, Start cuts it (%d areas, %ld px a frame at most, %.4f px off path)\n",
           worst_areas, worst_px, worst);
}

// The death redraws little: each drop's old and new box, merged down to what LVGL keeps.
static void test_death_redraw()
{
    Game g(4);
    g.start();
    Snapshot p = snapshot(g);
    int hits = 0;
    int worst_count = 0;
    long worst_px = 0;
    int frames = 0;
    for (int i = 0; (i < 60 * 120) && !(hits && !g.dying()); i++) {
        g.step(1.0f / 60);
        Snapshot n = snapshot(g);
        Redraw r = plan_redraw(p, n);
        if (g.hits() != hits) {
            hits = g.hits();
            CHECK(r.full, "the hit's frame redraws everything (new colors)");
        } else if (hits) {
            frames++;
            long px = 0;
            for (int k = 0; k < r.count; k++) {
                px += area_px(r.areas[k]);
            }
            worst_count = std::max(worst_count, r.count);
            worst_px = std::max(worst_px, px);
            CHECK(!r.full, "a death frame redraws only what moved");
        }
        p = n;
    }
    CHECK(hits == 1 && frames > 30, "a whole death played (%d frames)", frames);
    CHECK(worst_count <= MAX_DRAWN_AREAS, "never more areas than LVGL keeps (%d)", worst_count);
    CHECK(worst_px < 480 * 480 / 8, "a death frame redraws a small part of the screen (%ld px at most)", worst_px);
    Redraw m;
    for (int i = 0; i < 40; i++) {
        Area a;
        a.x1 = (int16_t)(i * 11);
        a.y1 = (int16_t)((i * 37) % 400);
        a.x2 = (int16_t)(a.x1 + 8);
        a.y2 = (int16_t)(a.y1 + 8);
        m.add_always(a, a);
    }
    Area all;
    for (int i = 0; i < m.count; i++) {
        all = join(all, m.areas[i]);
    }
    m.merge_to(MAX_DRAWN_AREAS);
    Area after;
    for (int i = 0; i < m.count; i++) {
        after = join(after, m.areas[i]);
    }
    CHECK(m.count == MAX_DRAWN_AREAS && after == all, "merging keeps every pixel covered (%d areas)", m.count);
    printf("ok   orbit: the death redraws %d areas and %ld px a frame at most\n", worst_count, worst_px);
}

static void test_colors()
{
    CHECK(COLOR_SET[LIGHT_RED] == 0xF28989 && COLOR_SET[NEON_GREEN] == 0x99FF90 && COLOR_SET[DARK_GREY] == 0x272727,
          "the color set's values");
    const Palette &blue = GROUPS[0].palettes[1];
    CHECK(strcmp(blue.name, "Light Blue") == 0 && blue.rgb(Item::BACKGROUND) == 0x79B6E9 && blue.rgb(Item::TRACK) == 0xFFFFFF &&
          blue.rgb(Item::PLAYER) == 0xF28989 && blue.rgb(Item::OBSTACLE) == blue.rgb(Item::BACKGROUND),
          "Light Blue: blue background, white track, red balls, notches cut in the background color");
    CHECK(strcmp(GROUPS[0].palettes[0].name, "Light Pink") == 0 && strcmp(GROUPS[4].palettes[6].name, "Neon Green") == 0,
          "groups in the scene's order");
    const Palette &neon = GROUPS[4].palettes[0];
    CHECK(neon.rgb(Item::BACKGROUND) == 0 && neon.rgb(Item::TEXT) == neon.rgb(Item::PLAYER) && neon.rgb(Item::TRACK) == 0x3E3E3E,
          "Neon: black background, the score in the ball color");
    CHECK(GROUPS[5].palettes[0].rgb(Item::PLAYER) == 0 && GROUPS[6].palettes[0].rgb(Item::PLAYER) == 0xFFFFFF, "B&W and W&B");
    CHECK(GROUPS[2].palettes[0].rgb(Item::TRACK) == 0x272727 && GROUPS[3].palettes[0].rgb(Item::BACKGROUND) == 0x272727,
          "Dark Track and Dark Background");
    // GetRandomPalette never gives the same palette twice in a row within a group (a restart after a hit).
    Game g(9);
    g.start();
    bool repeat = false;
    std::set<const Palette *> seen;
    const Palette *prev = &g.palette();
    seen.insert(prev);
    for (int i = 0; i < 60; i++) {
        int hits = g.hits();
        for (int k = 0; (k < 60 * 120) && (g.hits() == hits); k++) {
            g.step(1.0f / 60);
        }
        CHECK(g.hits() == hits + 1, "a game with no flips ends on a notch");
        repeat = repeat || (&g.palette() == prev);
        prev = &g.palette();
        seen.insert(prev);
        CHECK(g.palette_group() == 0, "a restart in stage 1 takes a light color");
    }
    CHECK(!repeat, "no light color twice in a row");
    CHECK(seen.size() == 5, "all 5 light colors come up");
    // The menu is always a stage 1 set, whatever the best score; the game keeps it; the menu keeps it after a
    // run that stayed in stage 1.
    Game b(5);
    Scores s;
    s.top[0] = 95;
    b.set_scores(Mode::EQUIDISTANT, s);
    bool menu_stage1 = b.palette_group() == 0;
    bool start_keeps = true;
    bool menu_keeps = true;
    for (int i = 0; i < 200; i++) {
        const Palette *menu = &b.palette();
        b.start();
        start_keeps = start_keeps && (&b.palette() == menu) && (b.palette_group() == 0);
        b.to_menu();
        menu_keeps = menu_keeps && (&b.palette() == menu);
        menu_stage1 = menu_stage1 && (b.palette_group() == 0);
    }
    CHECK(menu_stage1, "with a best of 95 the menu still shows a stage 1 color set");
    CHECK(start_keeps, "a game started from the menu keeps the menu's color set");
    CHECK(menu_keeps, "back to the menu from stage 1 keeps the color set");
    Game far(5);
    far.set_no_hits(true);
    far.start();
    for (int i = 0; (i < 60 * 60 * 3) && (far.stage() < 2); i++) {
        far.step(1.0f / 60);
    }
    CHECK(far.palette_group() != 0, "a run reached a later stage's colors");
    far.to_menu();
    CHECK(far.palette_group() == 0, "back to the menu from a later stage picks a stage 1 set again");
    CHECK(rgb565(0xFFFFFF) == 0xFFFF && rgb565(0xF28989) == 0xF451, "RGB565 (0x%04X)", rgb565(0xF28989));
    printf("ok   orbit: the original's color sets, in order, per stage, never the same twice in a row\n");
}

// The screen went dark during a run: the run ends as a normal game over (its score goes to LAST and counts for the
// top 3), the menu shows, and nothing happens on the menu or when the screen is on.
static void test_screen_off_ends_the_run()
{
    Game g(9);
    CHECK(!g.end_run_if_screen_off(true), "on the menu the screen going off does nothing");
    g.start();
    for (int i = 0; i < 30; i++) {
        g.step(0.05f);
    }
    CHECK(!g.end_run_if_screen_off(false) && g.screen() == Screen::GAME, "a lit screen leaves the run alone");
    int score = g.score();
    CHECK(g.end_run_if_screen_off(true), "the screen going off ends the run");
    CHECK(g.screen() == Screen::MENU, "and shows the menu, so waking does not drop into a run");
    CHECK(g.scores().last[0] == score, "the run's score counts as a game over");
    CHECK(!g.end_run_if_screen_off(true), "once on the menu it does nothing more");
    printf("ok   orbit: the screen going off ends the run and shows the menu, its score counted\n");
}

static void test_best_scores()
{
    Game g(1);
    Scores start;
    start.top[0] = 10;
    start.top[1] = 8;
    start.top[2] = 5;
    g.set_scores(Mode::SYMMETRIC, start);
    g.start();
    // Play a game to 11 by hand: drive the private score through passes is slow, so check the live rule through a
    // no hit game and a hit.
    g.set_no_hits(true);
    while (g.score() < 9) {
        g.step(1.0f / 60);
    }
    CHECK(g.scores().top[0] == 10 && g.scores().top[1] == 9 && g.scores().top[2] == 8, "at 9: 10, 9, 8 (%d %d %d)",
          g.scores().top[0], g.scores().top[1], g.scores().top[2]);
    while (g.score() < 11) {
        g.step(1.0f / 60);
    }
    CHECK(g.scores().top[0] == 11 && g.scores().top[1] == 10 && g.scores().top[2] == 8, "at 11: 11, 10, 8");
    g.take_save();
    g.to_menu();
    CHECK(g.take_save() && g.scores().last[0] == 11 && g.scores().last[1] == NO_SCORE, "the game over saves, with the last score");
    CHECK(g.scores(Mode::EQUIDISTANT).top[0] == 0, "the other mode's scores are its own");

    // The best line rides on the notch whose pass would beat the best.
    Game l(21);
    Scores b;
    b.top[0] = 4;
    l.set_scores(Mode::SYMMETRIC, b);
    l.set_no_hits(true);
    l.start();
    bool line_seen = false;
    bool line_right = true;
    while (l.score() < 8) {
        l.step(1.0f / 120);
        for (int k = 0; k < MAX_NOTCHES; k++) {
            if (l.notch(k).on && l.notch(k).line) {
                line_seen = true;
                line_right = line_right && (l.introduced() >= 5) && (l.score() < 5);
            }
        }
    }
    CHECK(line_seen && line_right, "the best line shows on the 5th notch for a best of 4, until it is passed");

    char text[SAVE_MAX];
    Scores sym, eq;
    sym.top[0] = 127;
    sym.top[1] = 112;
    sym.top[2] = 97;
    sym.push_last(32);
    sym.push_last(4);
    sym.push_last(12);
    eq.top[0] = 40;
    eq.push_last(3);
    CHECK(sym.last[0] == 12 && sym.last[1] == 4 && sym.last[2] == 32, "the last 3, newest first");
    CHECK(save_text(Mode::EQUIDISTANT, true, sym, eq, text, sizeof(text)) &&
          strcmp(text, "O2 1 1 127 112 97 12 4 32 40 0 0 3 -1 -1") == 0, "saved line: %s", text);
    Mode mode = Mode::SYMMETRIC;
    bool muted = false;
    Scores ls, le;
    CHECK(load_text(text, &mode, &muted, &ls, &le) && mode == Mode::EQUIDISTANT && muted && ls.top[1] == 112 &&
          ls.last[0] == 12 && ls.last[2] == 32 && le.top[0] == 40 && le.last[0] == 3 && le.last[1] == NO_SCORE,
          "and read back");
    // The first board version's line still reads: its one last score goes first, 0 meant none.
    CHECK(load_text("O1 0 0 127 112 97 12 40 31 9 0", &mode, &muted, &ls, &le) && mode == Mode::SYMMETRIC &&
          ls.top[0] == 127 && ls.last[0] == 12 && ls.last[1] == NO_SCORE && le.top[2] == 9 && le.last[0] == NO_SCORE,
          "an O1 line still reads");
    char longest[SAVE_MAX];
    Scores big;
    big.top[0] = big.top[1] = big.top[2] = 1000000;
    big.last[0] = big.last[1] = big.last[2] = 1000000;
    CHECK(save_text(Mode::SYMMETRIC, false, big, big, longest, sizeof(longest)) && strlen(longest) < 128,
          "the longest line fits settings_store (%zu bytes)", strlen(longest));
    CHECK(!load_text("", &mode, &muted, &ls, &le) && !load_text("O1 0 0 1 2 3 0 0 0 0 0", &mode, &muted, &ls, &le) &&
          !load_text("O3 0 0 0 0 0 0 0 0 0 0", &mode, &muted, &ls, &le) && !load_text("O1 0 0 3 2 1 0 0 0 0", &mode, &muted, &ls, &le) &&
          !load_text("O1 2 0 3 2 1 0 0 0 0 0", &mode, &muted, &ls, &le) && !load_text("O1 0 2 3 2 1 0 0 0 0 0", &mode, &muted, &ls, &le) &&
          !load_text("O2 0 0 3 2 1 -2 0 0 0 0 0 0 0 0", &mode, &muted, &ls, &le) &&
          !load_text("O2 0 0 3 2 1 0 0 0 0 0 0 0 0", &mode, &muted, &ls, &le) &&
          !load_text("O2 0 0 3 2 1 0 0 0 0 0 0 0 0 0 0", &mode, &muted, &ls, &le),
          "rejects empty, out of order, other versions, short and long lines, bad switches, a last below -1");

    ShortPress p;
    CHECK(!p.update(true, 0) && p.update(false, 300), "Middle acts on a short press's release");
    CHECK(!p.update(true, 1000) && !p.update(false, 1800), "and never on a long one (the power key)");
    printf("ok   orbit: the top 3 per mode move up live, the best line, the saved line, Middle's short press\n");
}

// The pixels draw_radial puts on screen for a box: its ends rounded to whole pixels (the app's lv_draw_line).
static bool same_drawn(const RadialBox &a, const RadialBox &b)
{
    return std::lround(a.x1) == std::lround(b.x1) && std::lround(a.y1) == std::lround(b.y1) &&
           std::lround(a.x2) == std::lround(b.x2) && std::lround(a.y2) == std::lround(b.y2);
}

static bool inside(const Area &in, const Area &out)
{
    return in.empty() || ((out.x1 <= in.x1) && (out.x2 >= in.x2) && (out.y1 <= in.y1) && (out.y2 >= in.y2));
}

// Every frame where a notch or its best line lands on other pixels redraws where it was and where it is. The notch
// that carries the line slides to its lane inside the line's box, so its area alone does not show the move.
static void test_best_line_redraw()
{
    const int bests[] = {4, 12, 40};  // a still stage (0 and 1) and a turning one (2)
    int moves = 0;
    int missed = 0;
    int line_moves = 0;
    for (int best : bests) {
        Game g(best);
        Scores sc;
        sc.top[0] = best;
        g.set_scores(Mode::SYMMETRIC, sc);
        g.set_no_hits(true);
        g.start();
        Game prev = g;
        Snapshot before = snapshot(g);
        while (g.score() < best + 2) {
            g.step(1.0f / 60);
            Snapshot after = snapshot(g);
            Redraw r = plan_redraw(before, after);
            for (int i = 0; i < MAX_NOTCHES; i++) {
                const Notch &a = prev.notch(i);
                const Notch &b = g.notch(i);
                if (!a.on || !b.on) {
                    continue;
                }
                bool notch_moved = !same_drawn(notch_box(prev, i), notch_box(g, i));
                bool line_moved = (a.line != b.line) || (b.line && !same_drawn(line_box(prev, i), line_box(g, i)));
                if (!notch_moved && !line_moved) {
                    continue;
                }
                moves++;
                line_moves += (a.line || b.line) ? 1 : 0;
                if (r.full) {
                    continue;
                }
                Area need = join(notch_box(prev, i).area, notch_box(g, i).area);
                if (a.line) {
                    need = join(need, line_box(prev, i).area);
                }
                if (b.line) {
                    need = join(need, line_box(g, i).area);
                }
                bool covered = false;
                for (int k = 0; k < r.count; k++) {
                    covered = covered || inside(need, r.areas[k]);
                }
                missed += covered ? 0 : 1;
            }
            prev = g;
            before = after;
        }
    }
    CHECK(line_moves > 0, "the best line showed and moved");
    CHECK(missed == 0, "every notch and best line move is redrawn (%d of %d moves missed)", missed, moves);
    printf("ok   orbit: the notch with the best line and the line itself redraw on every move (%d moves)\n", moves);
}

// The play screen's extras: the corners show LAST and TOP live, and each redraws only its own small area when it
// changes.
static void test_play_extras()
{
    // The in-game corner lists are the menu's: LAST at the left edge, TOP at the right edge, one box each, wide
    // enough for a 4 digit score, inside the glass, covering the label and all three rows.
    Area la = list_area(false);
    Area ta = list_area(true);
    CHECK(la.x1 <= LIST_LEFT && la.x1 >= LIST_LEFT - 8 && ta.x2 >= LIST_RIGHT && ta.x2 <= LIST_RIGHT + 8 &&
          la.y1 == ta.y1 && la.y2 == ta.y2 && la.x1 >= 14 && ta.x2 <= SCREEN - 14, "LAST and TOP boxes sit at the menu's edges, inside the glass");
    CHECK(ta.x2 - ta.x1 >= 4 * 21 && ta.y1 <= LIST_LABEL_CY - 5 &&
          ta.y2 >= list_row_cy(2, true) + SCORE_SMALL_PX / 2, "a box covers a 4 digit score, the label and three rows");
    // The corner lists: the first row close under the label, the rows 2 px apart, TOP's first row larger.
    int first_top = list_row_cy(0, false) - SCORE_SMALL_PX / 2;
    CHECK(first_top - (LIST_LABEL_CY + (LABEL_SMALL_CAP + 1) / 2) == LIST_LABEL_GAP && LIST_LABEL_GAP <= 6,
          "a list's first row starts %d px under its label", first_top - (LIST_LABEL_CY + 5));
    CHECK(list_row_cy(1, false) - list_row_cy(0, false) == SCORE_SMALL_PX + LIST_ROW_GAP &&
          list_row_cy(0, true) - SCORE_MID_PX / 2 == first_top &&
          list_row_cy(1, true) - SCORE_SMALL_PX / 2 == first_top + SCORE_MID_PX + LIST_ROW_GAP,
          "rows 2 px apart, TOP's first one 21 px tall (%d %d %d / %d %d %d)", list_row_cy(0, false),
          list_row_cy(1, false), list_row_cy(2, false), list_row_cy(0, true), list_row_cy(1, true), list_row_cy(2, true));

    // A stage-by-stage game: the stage follows the colors that show, and the best rises live.
    Game g(9);
    Scores s;
    s.top[0] = 5;
    g.set_scores(Mode::SYMMETRIC, s);
    g.set_no_hits(true);
    g.start();
    Snapshot before = snapshot(g);
    bool stage_follows = true;
    bool best_live = true;
    bool best_redrawn = true;
    int stages_seen = 0;
    for (int i = 0; (i < 60 * 60 * 3) && (g.stage() < 3); i++) {
        int stage = g.stage();
        int group = g.palette_group();
        g.step(1.0f / 60);
        Snapshot after = snapshot(g);
        Redraw r = plan_redraw(before, after);
        stage_follows = stage_follows && (g.stage() == g.palette_group());
        best_live = best_live && (g.scores().top[0] == ((g.score() > 5) ? g.score() : 5));
        if (g.stage() != stage) {
            stages_seen++;
            stage_follows = stage_follows && (g.palette_group() != group);
        }
        if (after.top[0] != before.top[0]) {
            bool covered = r.full;
            for (int k = 0; k < r.count; k++) {
                covered = covered || (r.areas[k] == list_area(true));
            }
            best_redrawn = best_redrawn && covered;
        }
        before = after;
    }
    CHECK(stages_seen == 3 && stage_follows, "the stage follows the palette as each stage's colors start (%d stages)", stages_seen);
    CHECK(best_live && best_redrawn, "TOP's first row rises with the run and its corner redraws when it does");
    Snapshot a = snapshot(g);
    g.step(1.0f / 60);
    Redraw quiet = plan_redraw(a, snapshot(g));
    bool small = !quiet.full;
    for (int k = 0; k < quiet.count; k++) {
        small = small && !(quiet.areas[k] == list_area(true));
    }
    CHECK(small || (g.score() != a.score), "a frame where neither changes leaves them alone");

    // TOP's rows take the run's score as it climbs in, LAST changes after a run, and each redraws only its own box.
    {
        Game h(9);
        Scores hs;
        hs.top[0] = 3;
        hs.top[1] = 2;
        hs.top[2] = 1;
        h.set_scores(Mode::SYMMETRIC, hs);
        h.set_no_hits(true);
        h.start();
        Snapshot p = snapshot(h);
        bool only_top = true;
        bool top_moved = false;
        bool last_untouched = true;
        for (int i = 0; (i < 60 * 60) && (h.score() < 6); i++) {
            h.step(1.0f / 60);
            Snapshot n = snapshot(h);
            Redraw r = plan_redraw(p, n);
            bool has_top = false, has_last = false;
            for (int k = 0; k < r.count; k++) {
                has_top = has_top || (r.areas[k] == list_area(true));
                has_last = has_last || (r.areas[k] == list_area(false));
            }
            bool changed = (p.top[0] != n.top[0]) || (p.top[1] != n.top[1]) || (p.top[2] != n.top[2]);
            top_moved = top_moved || changed;
            only_top = only_top && (r.full || (has_top == changed));
            last_untouched = last_untouched && !has_last;
            p = n;
        }
        CHECK(top_moved && only_top && last_untouched && snapshot(h).top[0] == h.score() && h.score() >= 6,
              "TOP takes the run's score live and redraws only when a number changes, LAST stays put");
        Snapshot q = snapshot(h);
        h.to_menu();
        Snapshot m2 = snapshot(h);
        CHECK(m2.last[0] == q.top[0] || m2.last[0] == h.scores().last[0], "LAST gets the run after it ends");
        Redraw lr = plan_redraw(q, m2);
        CHECK(lr.full || lr.count > 0, "the menu after a run redraws");
    }

    // The dashed line: 6 whole dashes of 8 px across the whole track, 4 px of bare track at each end and the gaps
    // between them all the same (5.2 px), 6 px wide at 45 %. The old line was 4 dashes over 70 % of the track, 4 px
    // wide at 55 %.
    float from, to;
    int dashes = 0;
    float first_from = -1;
    float last_to = 0;
    float prev_to = 0;
    bool whole = true;
    bool even_gaps = true;
    for (int k = 0; line_dash(k, &from, &to); k++) {
        dashes++;
        first_from = (k == 0) ? from : first_from;
        whole = whole && near(to - from, 8, 0.001f);
        even_gaps = even_gaps && ((k == 0) || near(from - prev_to, 5.2f, 0.001f));
        prev_to = to;
        last_to = to;
    }
    const float inner = (float)(RING_OUTER_PX - RING_WIDTH_PX);
    CHECK(dashes == 6 && whole && even_gaps && LINE_WIDTH_PX == 6 && LINE_OPA == 115,
          "the best line: %d whole 8 px dashes 5.2 px apart, 6 px wide, at 45 %%", dashes);
    CHECK(first_from == 137 && last_to == 211 && first_from - inner == 4 && RING_OUTER_PX - last_to == 4,
          "from 137 to 211 px: 4 px of bare track at each end (%.1f to %.1f)", first_from, last_to);
    printf("ok   orbit: the stage, the corner best, the dashed best line's dashes\n");
}


// The menu's key tabs: Poker's places and sizes, the button color with a brighter flash for 140 ms, clear of the
// corner lists.
static void test_menu_tabs()
{
    CHECK(TAB_X[0] + TAB_W / 2 == 126 && TAB_X[1] + TAB_W / 2 == 240 && TAB_X[2] + TAB_W / 2 == 354 && TAB_W == 52 &&
          TAB_H == 20 && TAB_RADIUS == 10, "the tabs are centered where Poker's are, under the keys, 20 px tall");
    // The menu's ring and balls are the game's: the same ring, the balls at 9 and 3 o'clock where a game starts.
    Game menu(3);
    Game play(3);
    play.start();
    CHECK(RING_TOP_PX == 25, "the ring's top at 12 o'clock is 25 px down");
    bool same = true;
    for (int i = 0; i < 2; i++) {
        int mx, my, mr, px, py, pr;
        ball_px(menu, i, &mx, &my, &mr);
        ball_px(play, i, &px, &py, &pr);
        same = same && (mx == px) && (my == py) && (mr == pr) && (mr == (int)std::lround(BALL_R * PX));
    }
    CHECK(same, "the menu's balls are where and as large as a game's");
    // Every tab, flashed or not, keeps at least 3 clear px over the full size ring, across its whole width.
    int worst_gap = 999;
    for (int i = 0; i < 3; i++) {
        for (bool flash : {false, true}) {
            Area t = tab_area(i, flash);
            for (int x = t.x1; x <= t.x2; x++) {
                float dx = (float)x + 0.5f - CX;
                float ro = (float)RING_OUTER_PX;
                float ring_top = CY - std::sqrt(ro * ro - dx * dx);
                int gap = (int)std::floor(ring_top) - (t.y2 + 1);  // whole clear rows under the tab
                worst_gap = std::min(worst_gap, gap);
            }
        }
    }
    CHECK(worst_gap >= TAB_RING_GAP, "the tabs clear the ring by %d px at least (3 wanted)", worst_gap);
    // The icons fit the shorter tab: 2 px or more of tab above and under each.
    for (int i = 0; i < 3; i++) {
        for (bool flash : {false, true}) {
            Area t = tab_area(i, flash);
            int cy = tab_icon_cy(flash);
            int h = tab_icon_half_h(i);
            CHECK(cy - h >= 2 && cy + h <= t.y2 - 2, "tab %d's icon fits (rows %d to %d of 0 to %d)", i, cy - h, cy + h, t.y2);
        }
    }
    CHECK(tab_icon_half_h(0) == 5 && tab_icon_half_h(1) == 7 && tab_icon_half_h(2) == 7,
          "the icons: the mode 10 px tall, the speaker and play 15 px");
    Area a = tab_area(0, false);
    Area f = tab_area(0, true);
    CHECK(a.y1 == 0 && a.y2 == TAB_H - 1 && f.y2 == TAB_FLASH_H - 1 && f.x1 == a.x1 && f.x2 == a.x2,
          "on the top edge; a flash makes it 2 px longer");
    const Palette &p = GROUP_0[0];
    CHECK(tab_rgb(p, false) == p.rgb(Item::BUTTON) && tab_rgb(p, true) == brighten(p.rgb(Item::BUTTON), 1.22f),
          "the color set's button color, brighter in a flash");
    CHECK(brighten(0x808080, 1.22f) == 0x9c9c9c && brighten(0xF0F0F0, 1.22f) == 0xFFFFFF, "brighten clamps at white");
    CHECK(tab_flashing(1000, 1000) && tab_flashing(1000, 1139) && !tab_flashing(1000, 1140) &&
          tab_flashing(0xFFFFFFF0u, 0x50), "a flash lasts 140 ms, across the clock's wrap");
    // The lists' labels start below the flashed tabs or beside them.
    CHECK(TAB_X[0] > 28 + 40 && TAB_X[2] + TAB_W < 452 - 40, "the corner lists keep 40 px beside the outer tabs");
    CHECK(tab_area(0, true).y2 < LIST_LABEL_CY - 6, "the flashed tabs end above the lists' labels");
    // The mode icon follows the left ball: on the outer lane in Symmetric it flips inward (right), on the inner
    // lane in Equidistant outward (left), and a Mode press turns the arrow at once.
    Game sym(5, Mode::SYMMETRIC);
    Game eq(5, Mode::EQUIDISTANT);
    CHECK(near(sym.ball_deg(MODE_ICON_BALL), 270, 0.01f), "the icon's ball is the one at 9 o'clock");
    CHECK(sym.ball(MODE_ICON_BALL).v == 0 && mode_ball_outer(sym) && mode_arrow_right(sym),
          "Symmetric: the left ball on the outer lane, the arrow right");
    CHECK(eq.ball(MODE_ICON_BALL).v == 1 && !mode_ball_outer(eq) && !mode_arrow_right(eq),
          "Equidistant: the left ball on the inner lane, the arrow left");
    sym.toggle_mode();
    CHECK(!mode_arrow_right(sym), "a Mode press turns the arrow while the ball glides");
    run(sym, 0.3f);
    CHECK(!mode_arrow_right(sym) && sym.ball(MODE_ICON_BALL).v == 1, "and it stays once the ball lands inside");
    // A real flip goes the way the arrow points: right for the left ball is toward the center, a smaller lane.
    for (Mode m : {Mode::SYMMETRIC, Mode::EQUIDISTANT}) {
        Game f(5, m);
        bool right = mode_arrow_right(f);
        f.start();
        float before = f.ball(MODE_ICON_BALL).lane_r();
        f.press();
        run(f, 0.2f);
        float after = f.ball(MODE_ICON_BALL).lane_r();
        CHECK(right == (after < before), "the flip goes where the arrow points (%s)", (m == Mode::SYMMETRIC) ? "Symmetric" : "Equidistant");
    }
    // The icon's pieces stay inside the tab, the ball on the side it sits and the tip on the side it goes.
    for (bool right : {true, false}) {
        ModeIconX m = mode_icon_x(126, right);
        int lo = std::min(m.ball_x - MODE_BALL_PX / 2, m.tip_x);
        int hi = std::max(m.ball_x + MODE_BALL_PX / 2, m.tip_x);
        CHECK(lo >= TAB_X[0] + 4 && hi <= TAB_X[0] + TAB_W - 4, "the mode icon fits the tab with 4 px to spare (%d to %d)", lo, hi);
        CHECK(right ? (m.ball_x < m.tail_x && m.tail_x < m.tip_x) : (m.ball_x > m.tail_x && m.tail_x > m.tip_x),
              "the ball, then the arrow pointing %s", right ? "right" : "left");
    }
    CHECK(MODE_BALL_PX == 10 && MODE_SHAFT_LEN_PX == 16 && MODE_GAP_PX == 6, "a 10 px ball, a 6 px gap, a 16 px shaft");
    for (bool right : {true, false}) {
        ModeIconX m = mode_icon_x(240, right);
        int ball_edge = m.ball_x + (right ? 1 : -1) * (MODE_BALL_PX / 2);
        CHECK(std::abs(m.tail_x - ball_edge) == MODE_GAP_PX, "a clear 6 px from the ball's edge to the tail");
        int lo = std::min(m.ball_x - MODE_BALL_PX / 2, m.tip_x);
        int hi = std::max(m.ball_x + MODE_BALL_PX / 2, m.tip_x);
        CHECK(std::abs((lo + hi) - 2 * 240) <= 1, "the group is centered in its tab (%d to %d)", lo, hi);
    }
    // The keys per screen.
    CHECK(key_action(Screen::MENU, 0) == KeyAction::MODE && key_action(Screen::MENU, 1) == KeyAction::SOUND &&
          key_action(Screen::MENU, 2) == KeyAction::START, "menu: First the mode, Middle the sound, Last starts");
    CHECK(key_action(Screen::GAME, 0) == KeyAction::MENU && key_action(Screen::GAME, 1) == KeyAction::SOUND &&
          key_action(Screen::GAME, 2) == KeyAction::FLIP, "game: First the menu, Middle the sound, Last flips");
    CHECK(key_action(Screen::GAME, 3) == KeyAction::NONE && key_action(Screen::MENU, -1) == KeyAction::NONE, "no other keys");
    CHECK(key_action(Screen::GAME, 1) == KeyAction::SOUND, "the game's Middle key toggles the sound");
    printf("ok   orbit: the menu's key tabs, the keys per screen\n");
}

static void test_redraw_plan()
{
    Game g(6);
    g.set_no_hits(true);
    g.start();
    run(g, 0.5f);
    Snapshot before = snapshot(g);
    int worst_count = 0;
    long worst_px = 0;
    int full = 0;
    for (int i = 0; i < 60 * 40; i++) {
        uint32_t serial = g.palette_serial();
        int score = g.score();
        g.step(1.0f / 60);
        Snapshot after = snapshot(g);
        Redraw r = plan_redraw(before, after);
        if (r.full) {
            full++;
            CHECK(g.palette_serial() != serial, "a full redraw only on a color change here (frame %d)", i);
        } else {
            long px = 0;
            for (int k = 0; k < r.count; k++) {
                px += (long)(r.areas[k].x2 - r.areas[k].x1 + 1) * (r.areas[k].y2 - r.areas[k].y1 + 1);
            }
            worst_count = (r.count > worst_count) ? r.count : worst_count;
            worst_px = (px > worst_px) ? px : worst_px;
            if (g.score() != score) {
                bool covered = false;
                Area s = score_area(g.score());
                for (int k = 0; k < r.count; k++) {
                    covered = covered || (r.areas[k].x1 <= s.x1 && r.areas[k].x2 >= s.x2 && r.areas[k].y1 <= s.y1 && r.areas[k].y2 >= s.y2);
                }
                CHECK(covered, "the score is redrawn when it changes");
            }
        }
        before = after;
    }
    CHECK(full >= 3, "the colors changed with the stages, each in one full redraw (%d)", full);
    CHECK(worst_count <= 32, "never more areas than LVGL keeps (%d)", worst_count);
    CHECK(worst_px < 480 * 480 / 4, "a frame redraws a small part of the screen (%ld px at most)", worst_px);
    // The ball's area while it orbits: about 19 px plus the move.
    Game m(6);
    m.start();
    Snapshot a = snapshot(m);
    m.step(1.0f / 60);
    Snapshot b = snapshot(m);
    Redraw r = plan_redraw(a, b);
    CHECK(!r.full && r.count == 2, "a quiet frame redraws the two balls only (%d areas)", r.count);
    // A hit: the colors change, so everything is redrawn.
    Game h(4);
    h.start();
    Snapshot p = snapshot(h);
    int hits = 0;
    bool full_after_hit = true;
    for (int i = 0; (i < 60 * 120) && (hits < 1); i++) {
        h.step(1.0f / 60);
        Snapshot n = snapshot(h);
        if (h.hits() > hits) {
            hits = h.hits();
            full_after_hit = plan_redraw(p, n).full;
        }
        p = n;
    }
    CHECK(hits == 1 && full_after_hit, "a hit redraws the whole screen");
    printf("ok   orbit: only the moving pieces redraw (%d areas, %ld px at most), all on a color change\n", worst_count, worst_px);
}

// Makes a clip the way tools/make_orbit_assets.py does.
static std::vector<uint8_t> make_clip(const std::vector<int16_t> &pcm, uint32_t rate)
{
    std::vector<uint8_t> c(CLIP_HEADER + (pcm.size() + 1) / 2, 0);
    memcpy(c.data(), "ODA1", 4);
    for (int k = 0; k < 4; k++) {
        c[4 + k] = (uint8_t)(rate >> (8 * k));
        c[8 + k] = (uint8_t)((uint32_t)pcm.size() >> (8 * k));
    }
    Adpcm enc;
    for (size_t i = 0; i < pcm.size(); i++) {
        uint8_t n = enc.encode(pcm[i]);
        c[CLIP_HEADER + i / 2] |= (i & 1) ? (uint8_t)(n << 4) : n;
    }
    return c;
}

static void test_sound()
{
    std::vector<int16_t> tone(AUDIO_RATE / 2);
    for (size_t i = 0; i < tone.size(); i++) {
        tone[i] = (int16_t)(12000 * std::sin(2 * PI * 440 * (float)i / AUDIO_RATE));
    }
    std::vector<uint8_t> clip = make_clip(tone, AUDIO_RATE);
    uint32_t rate = 0, n = 0;
    CHECK(clip_header(clip.data(), clip.size(), &rate, &n) && rate == AUDIO_RATE && n == tone.size(), "clip header");
    CHECK(!clip_header(clip.data(), clip.size() - 100, &rate, &n), "a cut short clip is refused");
    ClipReader r;
    r.start(clip.data() + CLIP_HEADER, n);
    double sig = 0, err = 0;
    for (size_t i = 0; i < tone.size(); i++) {
        int16_t v = r.next();
        sig += (double)tone[i] * tone[i];
        err += (double)(v - tone[i]) * (v - tone[i]);
    }
    double snr = 10 * std::log10(sig / err);
    CHECK(snr > 25, "IMA ADPCM keeps a 440 Hz tone (%.1f dB)", snr);
    // A voice at pitch 2 plays in half the time, at 0.7 in 1/0.7 of it; play() again restarts it.
    for (float pitch : {1.0f, 2.0f, 0.7f}) {
        Voice v;
        v.play(clip.data(), clip.size(), pitch, 1.0f);
        int32_t mix[256];
        int blocks = 0;
        while (v.on() && blocks < 1000) {
            memset(mix, 0, sizeof(mix));
            v.mix(mix, 256);
            blocks++;
        }
        float seconds = blocks * 256.0f / AUDIO_RATE;
        CHECK(near(seconds, 0.5f / pitch, 0.02f), "pitch %.1f plays %.2f s (expected %.2f)", pitch, seconds, 0.5f / pitch);
    }
    Voice v;
    v.play(clip.data(), clip.size(), 1.0f, JUMP_GAIN);
    int32_t mix[256] = {};
    v.mix(mix, 256);
    int32_t peak = 0;
    for (int32_t x : mix) {
        peak = (std::abs(x) > peak) ? std::abs(x) : peak;
    }
    CHECK(peak > 12000 * JUMP_GAIN * 0.8f && peak < 12000 * JUMP_GAIN * 1.2f, "the jump's gain (-9.8 dB, peak %d)", (int)peak);
    v.play(clip.data(), clip.size(), 1.0f, JUMP_GAIN);
    CHECK(v.on(), "a new jump restarts the sound");
    Voice bad;
    bad.play(nullptr, 0, 1.0f, 1.0f);
    CHECK(!bad.on(), "no clip, no sound");
    // The mix clips at 16 bit instead of wrapping.
    int32_t loud[3] = {40000, -40000, 1234};
    int16_t out[3];
    mix_to_pcm(loud, out, 3);
    CHECK(out[0] == 32767 && out[1] == -32768 && out[2] == 1234, "the mix clips");
    // The music stream decodes the same bytes as a clip, at the music's gain, and starts over cleanly.
    MusicStream m;
    std::vector<int32_t> a(512, 0), b(512, 0);
    m.mix(clip.data() + CLIP_HEADER, 256, a.data());
    m.restart();
    m.mix(clip.data() + CLIP_HEADER, 256, b.data());
    CHECK(a == b, "the song starts over the same at its end");
    // The balance stays the original's (the music 6 dB up), every gain 0.84 times the last build's.
    CHECK(near(MUSIC_GAIN / JUMP_GAIN, std::pow(10.0f, (-11.400904f + 6.0f + 6.991066f + 1.2918884f) / 20), 0.005f) &&
          near(DEATH_GAIN / JUMP_GAIN, std::pow(10.0f, (-14.221908f + 6.991066f) / 20), 0.005f),
          "the music and the effects keep the original's balance");
    printf("ok   orbit: the sound clips (IMA ADPCM, %.1f dB on a tone), pitch, restart, the original's balance\n", snr);
}

// The clip in path, decoded, with its lowest and highest samples; false when the file is not there (the media
// folder is not in git).
static bool clip_extremes(const char *path, int *lo, int *hi)
{
    FILE *f = fopen(path, "rb");
    if (f == nullptr) {
        return false;
    }
    std::vector<uint8_t> d;
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        d.insert(d.end(), buf, buf + n);
    }
    fclose(f);
    uint32_t rate = 0, samples = 0;
    if (!clip_header(d.data(), d.size(), &rate, &samples)) {
        return false;
    }
    ClipReader r;
    r.start(d.data() + CLIP_HEADER, samples);
    *lo = 0;
    *hi = 0;
    while (!r.done()) {
        int v = r.next();
        *lo = (v < *lo) ? v : *lo;
        *hi = (v > *hi) ? v : *hi;
    }
    return true;
}

// Louder without clipping (Sandy, 2026-12-04): the song, a jump and a death at their peaks together stay 1 dB
// under full scale through the real mix (the last build's gains reached 34762), the codec gives the speaker 10 dB
// more with its DAC still under 0 dB, and the music and effects come out at least 8 dB louder than before.
static void test_sound_levels()
{
    int32_t worst = mix_worst_peak(MUSIC_GAIN, JUMP_GAIN, DEATH_GAIN);
    CHECK(worst <= MIX_LIMIT && worst > MIX_LIMIT - 100, "the worst case mix peaks at %d, 1 dB under full scale (%d)",
          (int)worst, (int)MIX_LIMIT);
    CHECK(mix_worst_peak(0.5372f, 0.3855f, 0.1677f) > 32767, "the last build's gains clipped there (%d)",
          (int)mix_worst_peak(0.5372f, 0.3855f, 0.1677f));
    // The same through the mixer's own code: full scale effects at their gains over the song's peak.
    int32_t mix[1] = {(int32_t)((-SONG_PEAK * (int32_t)(MUSIC_GAIN * 32768.0f)) >> 15)};
    std::vector<uint8_t> loud(CLIP_HEADER + 64, 0);
    memcpy(loud.data(), "ODA1", 4);
    uint32_t rate = AUDIO_RATE, count = 128;
    memcpy(loud.data() + 4, &rate, 4);
    memcpy(loud.data() + 8, &count, 4);
    for (size_t i = CLIP_HEADER; i < loud.size(); i++) {
        loud[i] = 0xFF;  // every nibble down by the most: the predictor reaches -32768 and stays
    }
    int lo = 0;
    {
        ClipReader r;
        r.start(loud.data() + CLIP_HEADER, count);
        while (!r.done()) {
            int v = r.next();
            lo = (v < lo) ? v : lo;
        }
    }
    CHECK(lo == -CLIP_PEAK, "the test clip reaches full scale (%d)", lo);
    // Play both effects from the sample where the clip sits at full scale.
    Voice j, d;
    int32_t probe[128] = {};
    j.play(loud.data(), loud.size(), 1.0f, JUMP_GAIN);
    j.mix(probe, 128);
    int32_t jump_min = 0;
    for (int32_t v : probe) {
        jump_min = (v < jump_min) ? v : jump_min;
    }
    memset(probe, 0, sizeof(probe));
    d.play(loud.data(), loud.size(), 1.0f, DEATH_GAIN);
    d.mix(probe, 128);
    int32_t death_min = 0;
    for (int32_t v : probe) {
        death_min = (v < death_min) ? v : death_min;
    }
    mix[0] += jump_min + death_min;
    CHECK(-mix[0] == worst && -mix[0] <= MIX_LIMIT, "the mixer's own sum agrees (%d)", (int)-mix[0]);
    int16_t pcm[1];
    mix_to_pcm(mix, pcm, 1);
    CHECK(pcm[0] == mix[0], "and passes the clamp untouched");
    // The real clips, when the media folder is next to the checkout.
    int lo2 = 0, hi2 = 0;
    if (clip_extremes("../../../media/orbit-duet/song.oda", &lo2, &hi2)) {
        CHECK(-lo2 <= SONG_PEAK && hi2 <= SONG_PEAK, "the song's peaks (%d, %d) are within SONG_PEAK", lo2, hi2);
        printf("     the song's decoded peaks: %d, %d\n", lo2, hi2);
    }
    for (const char *clip : {"../../../media/orbit-duet/jump.oda", "../../../media/orbit-duet/death.oda"}) {
        if (clip_extremes(clip, &lo2, &hi2)) {
            CHECK(-lo2 <= CLIP_PEAK && hi2 <= CLIP_PEAK, "%s's peaks (%d, %d) are within CLIP_PEAK", clip, lo2, hi2);
        }
    }
    // The codec: 70 gave the DAC -11.5 dB, 90 gives -1.5 dB, at least 1 dB under its 0 dB (0xBF).
    CHECK(es8311_volume_reg(70) == 168 && near(es8311_reg_db(168), -11.5f, 0.01f), "70 was -11.5 dB on the DAC");
    int reg = es8311_volume_reg(CODEC_VOLUME);
    CHECK(es8311_reg_db(reg) <= -1.0f && reg < 0xBF, "the DAC stays under 0 dB (%.1f dB, 0x%02X)", es8311_reg_db(reg), reg);
    float music_now = 20 * std::log10(MUSIC_GAIN) + es8311_reg_db(reg);
    float music_was = 20 * std::log10(0.5372f) + es8311_reg_db(es8311_volume_reg(70));
    float jump_now = 20 * std::log10(JUMP_GAIN) + es8311_reg_db(reg);
    float jump_was = 20 * std::log10(0.3855f) + es8311_reg_db(es8311_volume_reg(70));
    CHECK(music_now - music_was >= 8.0f && jump_now - jump_was >= 8.0f, "louder: music %+.2f dB, effects %+.2f dB",
          music_now - music_was, jump_now - jump_was);
    printf("ok   orbit: louder (music %+.2f dB, effects %+.2f dB), worst case mix %d (%.2f dBFS), DAC %.1f dB\n",
           music_now - music_was, jump_now - jump_was, (int)worst, 20 * std::log10((float)worst / 32767), es8311_reg_db(reg));
}


// The glass's rounded corners (the waveshare-board skill's references/board.md, as the feedback page draws them):
// how far in from the side the visible glass starts at d px from the top or bottom edge.
static float glass_inset(float d)
{
    static const float G[][2] = {{95, 0}, {54, 4}, {42, 8}, {29, 16}, {20, 24}, {14, 32}, {6, 48}, {2, 64}, {0, 80}};
    if (d <= 0) {
        return 95;
    }
    for (size_t i = 1; i < sizeof(G) / sizeof(G[0]); i++) {
        if (d <= G[i][1]) {
            return G[i - 1][0] + (G[i][0] - G[i - 1][0]) * (d - G[i - 1][1]) / (G[i][1] - G[i - 1][1]);
        }
    }
    return 0;
}

// The corner lists at 999 (option 1 "Up and out", Sandy, 2026-12-04): every row's box clears the track and the
// glass. The box is the digits' full cells, so its corners come closer than the round ink: at 44 px and 3 px apart
// the third rows' boxes ran 6 (LAST) and 9 px (TOP) into the track; now the closest box keeps 2 px, its ink 3.8 px
// (the feedback page's measure with the real font).
static void test_list_clearance()
{
    float worst_track = 1e9f;
    float worst_glass = 1e9f;
    for (bool top_list : {false, true}) {
        for (int row = 0; row < 3; row++) {
            Area b = list_row_box(row, top_list, 999);
            float track = 1e9f;
            float glass = 1e9f;
            for (int y = b.y1; y <= b.y2; y++) {
                for (int x = b.x1; x <= b.x2; x++) {
                    float d = std::hypot((float)x - 240, (float)y - 240);
                    float c = (d >= (RING_OUTER_PX + 133) / 2.0f) ? d - 0.5f - RING_OUTER_PX : 133 - d - 0.5f;
                    track = std::fmin(track, c);
                    float dv = (float)std::min(y, SCREEN - 1 - y);
                    float dh = (float)std::min(x, SCREEN - 1 - x);
                    glass = std::fmin(glass, dh - glass_inset(dv));
                }
            }
            CHECK(track >= 2, "%s row %d at 999 clears the track (its box by %.1f px)", top_list ? "TOP" : "LAST", row + 1,
                  track);
            CHECK(glass >= 4, "%s row %d at 999 clears the glass (its box by %.1f px)", top_list ? "TOP" : "LAST", row + 1,
                  glass);
            worst_track = std::fmin(worst_track, track);
            worst_glass = std::fmin(worst_glass, glass);
            Area la = list_area(top_list);
            CHECK(b.x1 >= la.x1 && b.x2 <= la.x2 && b.y1 >= la.y1 && b.y2 <= la.y2, "the row is inside its list's redraw box");
        }
    }
    CHECK(list_row_box(0, true, 999).x2 == LIST_RIGHT && list_row_box(0, false, 999).x1 == LIST_LEFT &&
          list_row_box(0, true, 999).x2 - list_row_box(0, true, 999).x1 + 1 == 3 * SCORE_MID_PX,
          "the boxes end at TOP's right edge and start at LAST's left edge, a digit as wide as the font's size");
    printf("ok   orbit: the corner lists at 999 clear the track (%.1f px) and the glass (%.1f px)\n", worst_track,
           worst_glass);
}

// One dash mask as drawn, measured from its coverage: the ink (in whole pixels), where its middle is along the line
// and off it, its tilt and its width across. A pixel's coverage spreads the rectangle by a pixel's own spread (1/12 px
// squared in each direction), taken back out of the width.
struct DashInk {
    double ink = 0;
    double along = 0;    // px from the ring's center
    double side = 0;     // px off the line's axis
    double tilt = 0;     // degrees between the ink's long axis and the line
    double width = 0;    // px across
    double length = 0;   // px along
};

static DashInk measure_dash(const DashMask &m, float deg)
{
    double rad = deg * PI / 180.0;
    double ux = std::sin(rad), uy = std::cos(rad);
    double nx = uy, ny = -ux;
    double sw = 0, sx = 0, sy = 0;
    for (int py = 0; py < m.h; py++) {
        for (int px = 0; px < m.w; px++) {
            double w = m.at(px, py) / 255.0;
            sw += w;
            sx += w * (m.x + px + 0.5);
            sy += w * (m.y + py + 0.5);
        }
    }
    double mx = sx / sw, my = sy / sw;
    double cxx = 0, cyy = 0, cxy = 0, vt = 0, vq = 0;
    for (int py = 0; py < m.h; py++) {
        for (int px = 0; px < m.w; px++) {
            double w = m.at(px, py) / 255.0;
            double dx = m.x + px + 0.5 - mx, dy = m.y + py + 0.5 - my;
            cxx += w * dx * dx;
            cyy += w * dy * dy;
            cxy += w * dx * dy;
            double t = dx * ux + dy * uy, q = dx * nx + dy * ny;
            vt += w * t * t;
            vq += w * q * q;
        }
    }
    DashInk d;
    d.ink = sw;
    double ox = mx - (CX + 0.5), oy = my - (CY + 0.5);
    d.along = ox * ux + oy * uy;
    d.side = ox * nx + oy * ny;
    // The long axis of the covariance, against the line's direction (ux, uy).
    double ang = 0.5 * std::atan2(2 * cxy, cxx - cyy);
    double ax = std::cos(ang), ay = std::sin(ang);
    double dot = std::fabs(ax * ux + ay * uy);
    d.tilt = std::acos(dot > 1 ? 1 : dot) * 180.0 / PI;
    d.width = std::sqrt(12 * (vq / sw - 1.0 / 12));
    d.length = std::sqrt(12 * (vt / sw - 1.0 / 12));
    return d;
}

// The best line's dashes as exact rotated rectangles (option 1 of the best line page, Sandy, 2026-12-04). At the
// page's angles (0, 30, 45 and 70 degrees from the horizontal, and 66, the notch's angle in its run) every dash has
// the same ink, tilt and width, sits on the line's axis and is whole inside the track with the end gaps; the masks
// match full 16 x 16 sampling of every pixel; and at every angle they fit in the line's redraw box. The old dashes
// were LVGL lines between end points each rounded to whole px, so each had its own direction and width.
static void test_best_line_masks()
{
    const double band_in = RING_OUTER_PX - RING_WIDTH_PX;
    bool same = true;
    bool on_axis = true;
    bool in_track = true;
    bool exact = true;
    double worst_tilt = 0, worst_width = 0, worst_side = 0, worst_ink = 0;
    double ink0 = -1, width0 = -1;
    for (int a : {0, 30, 45, 66, 70}) {
        float deg = (float)(90 - a);
        LineMasks l;
        CHECK(line_masks_for(l, deg) && !line_masks_for(l, deg) && line_masks_for(l, deg + 0.01f),
              "the masks are made once per angle");
        line_masks_for(l, deg);
        float from, to;
        for (int k = 0; line_dash(k, &from, &to); k++) {
            const DashMask &m = l.dash[k];
            DashInk d = measure_dash(m, deg);
            ink0 = (ink0 < 0) ? d.ink : ink0;
            width0 = (width0 < 0) ? d.width : width0;
            worst_tilt = std::fmax(worst_tilt, d.tilt);
            worst_width = std::fmax(worst_width, std::fabs(d.width - width0));
            worst_side = std::fmax(worst_side, std::fabs(d.side));
            worst_ink = std::fmax(worst_ink, std::fabs(d.ink - ink0));
            same = same && (d.tilt < 0.5) && (std::fabs(d.width - 6) < 0.15) && (std::fabs(d.ink - 48) < 0.3) &&
                   (std::fabs(d.length - 8) < 0.15);
            // Along the line the 16 samples a pixel place each end within 1/32 px.
            on_axis = on_axis && (std::fabs(d.side) < 0.02) && (std::fabs(d.along - (from + to) / 2) < 0.04);
            for (int py = 0; py < m.h; py++) {
                for (int px = 0; px < m.w; px++) {
                    float x0 = (float)(m.x + px), y0 = (float)(m.y + py);
                    if (m.at(px, py) > 0) {
                        double rx = x0 + 0.5 - (CX + 0.5), ry = y0 + 0.5 - (CY + 0.5);
                        double r = std::sqrt(rx * rx + ry * ry);
                        in_track = in_track && (r >= band_in + 3) && (r <= RING_OUTER_PX - 3);
                    }
                    // Full sampling of the same pixel, no shortcut.
                    float rad = deg * PI / 180.0f;
                    float ux = std::sin(rad), uy = std::cos(rad);
                    float mid = (from + to) / 2;
                    float cx = CX + 0.5f + ux * mid, cy = CY + 0.5f + uy * mid;
                    int in = 0;
                    for (int sy = 0; sy < MASK_SAMPLES; sy++) {
                        for (int sx = 0; sx < MASK_SAMPLES; sx++) {
                            float dx = x0 + (sx + 0.5f) / MASK_SAMPLES - cx;
                            float dy = y0 + (sy + 0.5f) / MASK_SAMPLES - cy;
                            in += ((std::fabs(dx * ux + dy * uy) <= (to - from) / 2) &&
                                   (std::fabs(dx * uy - dy * ux) <= LINE_WIDTH_PX / 2)) ? 1 : 0;
                        }
                    }
                    int n = MASK_SAMPLES * MASK_SAMPLES;
                    exact = exact && (m.at(px, py) == (in * 255 + n / 2) / n);
                }
            }
        }
    }
    CHECK(same, "every dash the same at 0, 30, 45, 66 and 70 degrees: tilt within %.3f degrees of the line, width within "
          "%.3f px of the others, ink within %.3f px", worst_tilt, worst_width, worst_ink);
    CHECK(on_axis, "every dash centered on the line's axis (%.4f px off at most) at its place along it", worst_side);
    CHECK(in_track, "every inked pixel at least 3 px inside the track's edges: the end dashes whole, with their end gaps");
    CHECK(exact, "the masks match full 16 x 16 sampling of every pixel");
    bool fits = true;
    bool small = true;
    for (float deg = 0; deg < 360; deg += 0.37f) {
        LineMasks l;
        line_masks_for(l, deg);
        Area box = line_box_at(deg).area;
        for (const DashMask &m : l.dash) {
            small = small && (m.w <= 12) && (m.h <= 12);
            fits = fits && (m.x >= box.x1) && (m.y >= box.y1) && (m.x + m.w - 1 <= box.x2) && (m.y + m.h - 1 <= box.y2);
        }
    }
    CHECK(small, "a dash's mask is 12 px a side at most (its buffer holds %d)", DASH_MASK_MAX);
    CHECK(fits, "at every angle every dash's mask is inside the line's redraw box");
    printf("ok   orbit: the best line's dashes are exact rectangles, the same tilt and width at every angle\n");
}

// The line sits on the notch whose pass beats the best, centered on its angle (it rode 6.48 degrees past it), in a
// still stage and a turning one, and the masks drawn for it are centered on that notch.
static void test_best_line_on_notch()
{
    for (int best : {4, 40}) {
        Game g(21);
        Scores b;
        b.top[0] = best;
        g.set_scores(Mode::SYMMETRIC, b);
        g.set_no_hits(true);
        g.start();
        int seen = 0;
        bool centered = true;
        bool beats = true;
        bool masks_on_notch = true;
        int line_notch = -1;
        while (g.score() < best + 2) {
            int before = g.score();
            bool had = (line_notch >= 0) && g.notch(line_notch).line;
            g.step(1.0f / 60);
            if (had && !g.notch(line_notch).line) {
                beats = beats && (before == best) && (g.score() == best + 1);
                line_notch = -1;
            }
            for (int i = 0; i < MAX_NOTCHES; i++) {
                if (!g.notch(i).on || !g.notch(i).line) {
                    continue;
                }
                line_notch = i;
                seen++;
                centered = centered && (line_deg(g, i) == g.notch_deg(i));
                if ((seen % 20) == 1) {
                    LineMasks l;
                    line_masks_for(l, line_deg(g, i));
                    for (const DashMask &m : l.dash) {
                        DashInk d = measure_dash(m, g.notch_deg(i));
                        masks_on_notch = masks_on_notch && (std::fabs(d.side) < 0.02);
                    }
                }
            }
        }
        CHECK(seen > 0 && centered, "best %d: the line is centered on its notch's angle (%d frames)", best, seen);
        CHECK(beats, "best %d: passing the line's notch makes the score %d, a new best", best, best + 1);
        CHECK(masks_on_notch, "best %d: its dashes are drawn on the notch's axis", best);
    }
    printf("ok   orbit: the best line sits on the notch whose pass beats the best\n");
}

// The menu's BEST (Sandy's design, option 1 of the best line page): over the number, Now Medium 14 at 55 %, its
// capitals 10 bare rows over the digits, the number on y 250 and the label on y 202; the corner list of the top 3
// reads BEST. It was "BEST" under the number on 230, in Now Bold 16, and the corner list read TOP.
static void test_menu_best_label()
{
    int digits_top = MENU_BEST_CY - MENU_BEST_PX / 2;
    int caps_top = menu_best_label_cy() - 7;
    int caps_bottom = menu_best_label_cy() + LABEL_MENU_CAP_BOTTOM;
    CHECK(MENU_BEST_CY == 250 && menu_best_label_cy() == 202 && menu_best_top() == digits_top,
          "the number on y %d, the label on y %d", MENU_BEST_CY, menu_best_label_cy());
    CHECK(caps_bottom < digits_top && digits_top - caps_bottom - 1 == 10 && MENU_BEST_LABEL_GAP == 10,
          "the label over the number with 10 bare rows to the digits (capitals %d to %d, digits from %d)", caps_top,
          caps_bottom, digits_top);
    CHECK(caps_bottom - caps_top + 1 == LABEL_MENU_CAP && LABEL_MENU_CAP == 11, "Now Medium 14's 11 px capitals");
    CHECK(caps_top > CY - (RING_OUTER_PX - RING_WIDTH_PX) + 10, "inside the disc");
    CHECK(strcmp(MENU_BEST_LABEL, "BEST") == 0 && strcmp(TOP_LIST_LABEL, "BEST") == 0 && strcmp(LAST_LIST_LABEL, "LAST") == 0,
          "the menu's label and the corner list of the top 3 read BEST, the other corner LAST");
    printf("ok   orbit: the menu's BEST sits over its number, and the top 3 list reads BEST\n");
}

// The speaker: waves on Middle's tab with the sound on and the X with it off; the sound indicator shows the same:
// the X when a press turns the sound off and the waves when it turns it on (Sandy, 2026-12-04; it was the plain
// speaker).
static void test_speaker_icon()
{
    CHECK(tab_speaker_look(false) == SpeakerLook::WAVES, "the tab's speaker has waves while the sound is on");
    CHECK(tab_speaker_look(true) == SpeakerLook::CROSS, "the tab's speaker has the X while the sound is off");
    CHECK(indicator_speaker_look(true) == SpeakerLook::CROSS && indicator_speaker_look(true) == tab_speaker_look(true),
          "turning the sound off shows the tab's muted speaker, with the X");
    CHECK(indicator_speaker_look(false) == SpeakerLook::WAVES && indicator_speaker_look(false) == tab_speaker_look(false),
          "turning it on shows the tab's speaker with its sound waves");
    Area a = sound_icon_area();
    int wave_reach = (int)std::lround(WAVE_R[1] * SPEAKER_K);
    CHECK(a.x2 >= MUTE_ICON_CX + wave_reach + 1 && a.y1 <= MUTE_ICON_CY - wave_reach && a.y2 >= MUTE_ICON_CY + wave_reach,
          "the indicator's area holds the outer wave (%d px out) and its soft edge", wave_reach);
    printf("ok   orbit: the indicator shows the X when muted and the speaker with waves when the sound comes on\n");
}

// The speaker's masks (drawn on the tab and the indicator). The X: the same top and bottom, left and right and
// across both diagonals, ink in every row of its 9 x 9 box, its middle on the speaker's center row, clear of the
// cone, both strokes the same weight at each end. The body: the same top and bottom, and solid with no seam (in
// each column the ink only grows from the edge in to the middle row). LVGL's shapes it replaces were neither: the
// X a row taller below its middle, with the bottom ends sticking out, and a lighter seam across the cone's
// bottom half.
static void test_speaker_masks()
{
    const CrossMask &m = cross_mask();
    bool mirrored = true;
    for (int y = 0; y < CROSS_PX; y++) {
        for (int x = 0; x < CROSS_PX; x++) {
            int v = m.at(x, y);
            mirrored = mirrored && (v == m.at(x, CROSS_PX - 1 - y)) && (v == m.at(CROSS_PX - 1 - x, y)) && (v == m.at(y, x));
        }
    }
    CHECK(mirrored, "the X is the same top and bottom, left and right, and across its diagonal");
    bool every_row = true;
    for (int y = 0; y < CROSS_PX; y++) {
        int row = 0;
        for (int x = 0; x < CROSS_PX; x++) {
            row += m.at(x, y);
        }
        every_row = every_row && (row > 200);
    }
    CHECK(every_row, "ink in every row of its box, so nothing is cut");
    const int c = CROSS_PX / 2;
    CHECK((m.at(c, c) == 255) && (m.at(1, 1) == 255) && (m.at(CROSS_PX - 2, CROSS_PX - 2) == 255) && (m.at(c, 0) == 0) &&
          (m.at(0, c) == 0), "the strokes run corner to corner and cross solid in the middle");
    auto across = [&](int i) {
        int sum = 0;
        for (int d = -1; d <= 1; d++) {
            int x = i + d, y = i - d;
            if ((x >= 0) && (x < CROSS_PX) && (y >= 0) && (y < CROSS_PX)) {
                sum += m.at(x, y);
            }
        }
        return sum;
    };
    CHECK(across(1) == across(CROSS_PX - 2) && across(2) == across(CROSS_PX - 3),
          "each stroke has the same weight at its top end as at its bottom end (%d, %d)", across(1), across(CROSS_PX - 2));
    CHECK(CROSS_TOP + CROSS_PX / 2 == 0 && CROSS_TOP + CROSS_PX - 1 == -CROSS_TOP, "the X's middle row is the speaker's center row");
    CHECK(CROSS_LEFT - (BODY_LEFT + BODY_W) >= 1, "a clear column between the cone's tip and the X");
    const BodyMask &b = body_mask();
    bool body_mirrored = true;
    bool no_seam = true;
    for (int x = 0; x < BODY_W; x++) {
        for (int y = 0; y < BODY_H; y++) {
            body_mirrored = body_mirrored && (b.at(x, y) == b.at(x, BODY_H - 1 - y));
        }
        for (int y = 1; y <= BODY_H / 2; y++) {
            no_seam = no_seam && (b.at(x, y) >= b.at(x, y - 1));
        }
    }
    CHECK(body_mirrored, "the box and cone are the same top and bottom");
    CHECK(no_seam, "solid, with no seam across the cone");
    CHECK(BODY_TOP + BODY_H / 2 == 0 && b.at(0, BODY_H / 2) == 255 && b.at(BODY_W - 1, 0) > 100 && b.at(0, 0) == 0,
          "the box at the left on the center row, the cone 15 px tall at its tip");
    Area a = sound_icon_area();
    CHECK(a.x1 <= MUTE_ICON_CX + BODY_LEFT && a.x2 >= MUTE_ICON_CX + CROSS_LEFT + CROSS_PX - 1 &&
          a.y1 <= MUTE_ICON_CY + BODY_TOP && a.y2 >= MUTE_ICON_CY + BODY_TOP + BODY_H - 1,
          "the indicator's area holds the whole speaker");
    CHECK(tab_icon_half_h(1) == -BODY_TOP, "Middle's tab knows the speaker's height");
    printf("ok   orbit: the speaker is drawn from masks the same top and bottom: a 9 x 9 X and a seamless cone\n");
}

// Is a inside one of r's areas?
static bool redraws(const Redraw &r, const Area &a)
{
    if (r.full) {
        return true;
    }
    for (int k = 0; k < r.count; k++) {
        if (r.areas[k].x1 <= a.x1 && r.areas[k].x2 >= a.x2 && r.areas[k].y1 <= a.y1 && r.areas[k].y2 >= a.y2) {
            return true;
        }
    }
    return false;
}

// The sound indicator during play: top center under the Middle key, shown for 2.5 s after each Middle press in a
// run at 70 % of the text color, then fading out over 0.4 s, redrawn in its own small area at every step and
// never on the menu. The steady mute indicator it replaces stayed as long as the sound was off.
static void test_sound_indicator()
{
    Area a = sound_icon_area();
    CHECK(MUTE_ICON_CX == 241 && MUTE_ICON_CY == 10 && a.x1 >= TAB_X[1] && a.x2 < TAB_X[1] + TAB_W,
          "under the Middle key, where its tab draws the speaker (%d to %d)", a.x1, a.x2);
    CHECK(a.y1 >= 0 && a.y2 < RING_TOP_PX, "above the ring (rows %d to %d)", a.y1, a.y2);
    Area la = list_area(false);
    Area ta = list_area(true);
    CHECK(a.x1 > la.x2 && a.x2 < ta.x1, "clear of the corner lists");
    CHECK(MUTE_ICON_OPA == 179 && SOUND_ICON_HOLD_MS == 2500 && SOUND_ICON_FADE_MS == 400,
          "70 %% of the text color for 2.5 s, then a 0.4 s fade");
    // The timing.
    const uint32_t t0 = 4000000000u;  // close to the ms counter's wrap, which it must not mind
    SoundIcon off = sound_icon_pressed(true, t0);
    CHECK(sound_icon_opa(SoundIcon(), Screen::GAME, t0) == 0, "nothing before a press");
    CHECK(sound_icon_opa(off, Screen::GAME, t0) == 179 && sound_icon_opa(off, Screen::GAME, t0 + 2499) == 179,
          "full for 2.5 s");
    uint8_t mid = sound_icon_opa(off, Screen::GAME, t0 + 2700);
    CHECK(mid > 80 && mid < 100, "half way through the fade it is at half (%d)", mid);
    bool falling = true;
    for (uint32_t t = 2500; t < 2900; t += 15) {
        falling = falling && (sound_icon_opa(off, Screen::GAME, t0 + t + 15) <= sound_icon_opa(off, Screen::GAME, t0 + t));
    }
    CHECK(falling, "the fade only goes down");
    CHECK(sound_icon_opa(off, Screen::GAME, t0 + 2900) == 0 && sound_icon_opa(off, Screen::GAME, t0 + 60000) == 0,
          "gone after 2.9 s, though the sound stays off");
    CHECK(sound_icon_opa(off, Screen::MENU, t0 + 100) == 0, "never on the menu");
    SoundIcon kept = off;
    sound_icon_follow(kept, Screen::GAME, t0 + 2000);
    CHECK(kept.on, "kept while it shows");
    sound_icon_follow(kept, Screen::GAME, t0 + 2900);
    CHECK(!kept.on, "forgotten once faded");
    SoundIcon left = off;
    sound_icon_follow(left, Screen::MENU, t0 + 100);
    CHECK(!left.on, "and when the run goes to the menu, so the next run starts without it");
    // In a run: a press that mutes shows the X, one that unmutes the waves, each in its own small area.
    Game g(8);
    g.set_no_hits(true);
    g.start();
    run(g, 0.3f);
    uint32_t now = 1000;
    Snapshot before = snapshot(g, SoundIcon(), now);
    CHECK(before.sound_icon_opa == 0, "no indicator before a press");
    SoundIcon icon = sound_icon_pressed(true, now);
    g.step(1.0f / 60);
    now += 16;
    Snapshot shown = snapshot(g, icon, now);
    Redraw r = plan_redraw(before, shown);
    CHECK(shown.sound_icon_opa == 179 && shown.sound_icon_look == SpeakerLook::CROSS && !r.full && redraws(r, a),
          "muting shows the X in its own small area");
    // It holds without being drawn again, then every fade step redraws it, then it is taken away.
    Snapshot p = shown;
    bool held_quiet = true;
    int fade_steps = 0;
    bool every_step_drawn = true;
    while (now < 1000 + 3200) {
        g.step(1.0f / 60);
        now += 16;
        sound_icon_follow(icon, g.screen(), now);
        Snapshot n = snapshot(g, icon, now);
        Redraw q = plan_redraw(p, n);
        if (now - 1000 < SOUND_ICON_HOLD_MS) {
            held_quiet = held_quiet && (n.sound_icon_opa == 179);
            if (!q.full) {
                for (int k = 0; k < q.count; k++) {
                    held_quiet = held_quiet && !(q.areas[k] == a);
                }
            }
        } else if (n.sound_icon_opa != p.sound_icon_opa) {
            fade_steps++;
            every_step_drawn = every_step_drawn && redraws(q, a);
        }
        p = n;
    }
    CHECK(held_quiet, "steady at full for the hold, nothing redrawn for it");
    CHECK(fade_steps >= 20 && every_step_drawn, "the fade redraws it at every step (%d steps)", fade_steps);
    CHECK(p.sound_icon_opa == 0 && !icon.on, "and it is gone while the sound stays off");
    // Unmuting shows the speaker with waves.
    icon = sound_icon_pressed(false, now);
    g.step(1.0f / 60);
    now += 16;
    Snapshot on = snapshot(g, icon, now);
    CHECK(on.sound_icon_opa == 179 && on.sound_icon_look == SpeakerLook::WAVES && redraws(plan_redraw(p, on), a),
          "turning the sound on shows the speaker with waves");
    // A press while the other one shows switches the look in place.
    icon = sound_icon_pressed(true, now + 500);
    Snapshot again = snapshot(g, icon, now + 500);
    CHECK(again.sound_icon_look == SpeakerLook::CROSS && redraws(plan_redraw(on, again), a), "a second press redraws it with the X");
    Game m(8);
    CHECK(snapshot(m, sound_icon_pressed(true, 0), 10).sound_icon_opa == 0, "the menu shows no indicator (its Middle tab shows the state)");
    printf("ok   orbit: the sound indicator shows for 2.5 s after a Middle press in a run, then fades out in 0.4 s\n");
}

// A stage's color change during play swaps every color at once, in one whole frame (Sandy, 2026-12-04: the
// ripple from the center is gone), and the next frame is small redraws again.
static void test_stage_colors_one_frame()
{
    Game g(9);
    g.set_no_hits(true);
    g.start();
    Snapshot before = snapshot(g);
    for (int i = 0; (i < 60 * 60 * 2) && (g.stage() == 0); i++) {
        g.step(0.015f);
        Snapshot n = snapshot(g);
        if (n.palette == before.palette) {
            before = n;
        }
    }
    CHECK(g.stage() == 1 && g.screen() == Screen::GAME, "the run reached stage 2");
    Snapshot after = snapshot(g);
    CHECK(after.palette != before.palette, "with a new color set");
    Redraw swap = plan_redraw(before, after);
    CHECK(swap.full, "the stage's color change redraws the whole screen in that one frame");
    g.step(0.015f);
    Snapshot next = snapshot(g);
    Redraw r = plan_redraw(after, next);
    CHECK(!r.full && (r.count > 0), "the frame after it is small redraws again (%d areas)", r.count);
    printf("ok   orbit: a stage's new colors land in one whole frame, then small redraws\n");
}

int main()
{
    test_board_scale();
    test_orbit_and_flip_timing();
    test_modes();
    test_collision_polar();
    test_first_notch_and_reshuffle();
    test_stages_and_scoring();
    test_hit_restarts();
    test_death_matches_page();
    test_shake_formula();
    test_shake_frames();
    test_keys_during_death();
    test_menu_death();
    test_death_redraw();
    test_colors();
    test_screen_off_ends_the_run();
    test_best_scores();
    test_redraw_plan();
    test_best_line_redraw();
    test_play_extras();
    test_menu_tabs();
    test_list_clearance();
    test_best_line_masks();
    test_best_line_on_notch();
    test_menu_best_label();
    test_speaker_icon();
    test_speaker_masks();
    test_sound_indicator();
    test_stage_colors_one_frame();
    test_sound();
    test_sound_levels();
    if (s_failures) {
        printf("%d failure(s)\n", s_failures);
        return 1;
    }
    return 0;
}
