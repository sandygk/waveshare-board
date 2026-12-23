#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include "orbit_burst.hpp"
#include "orbit_colors.hpp"

// Orbit Duet, Sandy's own game, ported from the original Unity project (read only, on 1up:
// Projects/Games/Unity/Orbit Duet). The rules and numbers below come from its scripts and scene:
// GameManager, PlayerManager, GravityFlip, VerticalPositioner, RotationManager, ObstacleManager, Obstacle,
// IncreaseScoreOnObstaclePassed, RestartGameOnTriggerEnter, ScoreManager, Explosion, ShakeCameraOnExplosionStart,
// PaletteSetter, and Main.unity, Obstacle.prefab and Drop.prefab for the values. Lengths are the original's world
// units (the ring's outer edge is 10.18); orbit_view.hpp scales them to the board. Angles are the original's:
// degrees, counterclockwise, 0 is straight down from the center. Host tested (test/host/test_orbit.cpp).
//
// - Two balls ride the ring on opposite sides (the "down" ball starts at the bottom, the "up" ball at the top) and
//   orbit clockwise at 0.35 turns a second.
// - A press flips both balls across the track, between the outer lane and the inner lane, in 1/7 s. A press during
//   a flip is kept (one) and flips the ball back as soon as it lands.
// - Symmetric mode: both balls on the same lane. Equidistant: the up ball starts on the inner lane, so they flip
//   opposite ways.
// - Notches are boxes cut into the track at one of 5 positions: Enter (hidden inside the center), Inner, Center
//   (hits only a ball mid flip), Outer and Exit (hidden outside). Each stage starts a lap of notches at Enter,
//   evenly spaced from the top. When a ball has gone past a notch, the notch slides to a random lane (Inner,
//   Center or Outer) at 8 units a second, so the other ball meets it somewhere new half a lap later.
// - Passing a notch on a lane scores 1. Every notch moved onto a lane counts as introduced; when the count reaches
//   the next stage's number, each notch leaves through Exit after its next pass, and once all are gone the next
//   stage's lap starts (with its own notch count, notch rotation speed and color group).
// - A new stage's colors, like a restart's, change at once: everything in one frame (the app sends that frame to
//   the panel in one go, so it does not wipe down the screen).
// - The menu always shows a stage 1 color set; a game started from it keeps that set, and coming back to the menu
//   picks a stage 1 set again only when the current set is not one already.
// - A ball that touches a notch bursts and the game restarts at once at 0 (stage 0, a new light color). The balls
//   keep their places and never stop. The burst is Sandy's tuned death (orbit_burst.hpp): 15 drops fly out and back
//   to the ball, which regrows as they land, and the screen shakes for 0.1 s. Going to the menu with First kills
//   both balls: each bursts where it is and its drops fly back to its menu place (9 and 3 o'clock), where it
//   regrows, with one shake and one death sound, over the menu. Start ends those bursts at once (no drop is left,
//   the balls whole in place); the screen going off and the app pausing end any death at once with no burst.
// - The best scores (top 3 per mode) move up live while you play, as in the original, and are saved at a game
//   over that reached the top 3. Every game over (a hit or the menu) puts its score first in the mode's last 3.
namespace orbit {

constexpr float PI = 3.14159265358979f;

// The ring (Track.png: 2036 px at 100 px a unit, a hole of 1258 px; TerrainLimitsManager.Limits).
constexpr float TRACK_OUTER = 10.18f;
constexpr float TRACK_INNER = 6.29f;
// The balls (Player.png, CircleCollider2D radius 0.45) ride inside the track edges (LimitMode ShowAll).
constexpr float BALL_R = 0.45f;
constexpr float LANE_OUTER = TRACK_OUTER - BALL_R;  // 9.73
constexpr float LANE_INNER = TRACK_INNER + BALL_R;  // 6.74
constexpr float BALL_TURNS_PER_S = -0.35f;          // PlayerManager._speed: negative is clockwise
constexpr float FLIP_PER_S = 7.0f;                  // GravityFlip._verticalSpeed: lane to lane in 1/7 s
// Only the balls are turned a quarter turn from the original (Sandy, 2026-12-04): they rest at 3 and 9 o'clock
// on the menu, clear of the key tabs on the top edge. The notches keep the original angles (Sandy, 2026-12-05),
// so a game's first notch appears at the top. The player's rotation resets to this angle instead of 0.
constexpr float TURN_BASE_DEG = 90.0f;

// The notches (Obstacle.prefab): a 0.59 x 1.04 box whose center sits at one of these distances from the center.
enum class Pos : uint8_t { ENTER, INNER, CENTER, OUTER, EXIT };
constexpr float NOTCH_W = 0.59f;
constexpr float NOTCH_H = 1.04f;
constexpr float NOTCH_DIST[5] = {5.442f, 6.78f, 8.245f, 9.71f, 11.1f};
constexpr float NOTCH_SPEED = 8.0f;
// The pass trigger: a 2.283 x 4.063 box around the track at the notch's angle; a ball leaving it has passed.
constexpr float PASS_X = -0.026451766f;
constexpr float PASS_DIST = 8.31f - 0.095225334f;
constexpr float PASS_HW = 2.2828913f / 2;
constexpr float PASS_HH = 4.0627804f / 2;
// The best score line rides with the notch whose pass beats the best (Obstacle's Score Line). The board draws it
// dashed just past the notch, as option B4 "Comet" of the board mockup (orbit_view.hpp has its look).

// The stages (ObstacleManager._levels): the introduced count that starts it, its notches and their rotation in
// turns a second (positive is counterclockwise, against the balls).
struct Level {
    int score;
    int count;
    float speed;
};
constexpr int LEVEL_COUNT = 7;
constexpr Level LEVELS[LEVEL_COUNT] = {
    {0, 1, 0.0f}, {3, 3, 0.0f}, {30, 3, 0.05f}, {60, 5, -0.05f}, {90, 5, 0.0f}, {200, 5, 0.05f}, {300, 7, -0.05f},
};
constexpr int MAX_NOTCHES = 8;  // a full lap of 7, and the last notch of a stage still on its way out

// The screen: the ring centered on 240, 240 px with its outer edge at 215 px, so one world unit is 215 / 10.18 px.
constexpr float PX_PER_UNIT = 215.0f / TRACK_OUTER;
constexpr float SCREEN_CENTER = 240.0f;
// A burst ball this small (or smaller) does not hit (the tuner page's hitsNotch): it is gone until its first drop
// lands.
constexpr float HIT_MIN_SCALE = 0.02f;

enum class Mode : uint8_t { SYMMETRIC, EQUIDISTANT };
enum class Screen : uint8_t { MENU, GAME };
enum class BallState : uint8_t { ON_OUTER, ON_INNER, TO_OUTER, TO_INNER };

inline float wrap360(float a)
{
    float m = std::fmod(a, 360.0f);
    return (m < 0) ? m + 360.0f : m;
}

// Unity's Random, for the board and for tests (a seed gives the same game).
class Rng {
public:
    explicit Rng(uint32_t seed = 1) : _s(seed ? seed : 1) {}
    uint32_t next()
    {
        _s ^= _s << 13;
        _s ^= _s >> 17;
        _s ^= _s << 5;
        return _s;
    }
    float unit()  // [0, 1)
    {
        return (float)(next() >> 8) / 16777216.0f;
    }
    int range(int lo, int hi_excl)  // Random.Range(int, int)
    {
        return lo + (int)(next() % (uint32_t)(hi_excl - lo));
    }
    float range(float lo, float hi)  // Random.Range(float, float)
    {
        return lo + (hi - lo) * unit();
    }

private:
    uint32_t _s;
};

// Does a circle of radius rad, at distance r from the center and rel degrees from a box's angle, touch the box?
// The box is centered dist from the center along its angle, x off to the side, half sizes hw (across) and hh
// (along the radius). This is Unity's trigger test in the notch's own frame, where the ball sits at
// (r sin rel, r cos rel) with the second axis pointing out from the center along the notch.
inline bool touches(float rel_deg, float r, float rad, float x, float dist, float hw, float hh)
{
    float a = rel_deg * PI / 180.0f;
    float px = r * std::sin(a);
    float py = r * std::cos(a);
    float dx = std::fabs(px - x) - hw;
    float dy = std::fabs(py - dist) - hh;
    dx = (dx > 0) ? dx : 0;
    dy = (dy > 0) ? dy : 0;
    return (dx * dx + dy * dy) <= rad * rad;
}

inline bool touches_notch(float rel_deg, float r, float rad, float notch_dist)
{
    return touches(rel_deg, r, rad, 0.0f, notch_dist, NOTCH_W / 2, NOTCH_H / 2);
}

inline bool in_pass_zone(float rel_deg, float r, float rad)
{
    return touches(rel_deg, r, rad, PASS_X, PASS_DIST, PASS_HW, PASS_HH);
}

// The top 3 of one mode (0: none) and its last 3 scores, newest first (-1: none; a game can end at 0).
constexpr int NO_SCORE = -1;

struct Scores {
    int top[3] = {0, 0, 0};
    int last[3] = {NO_SCORE, NO_SCORE, NO_SCORE};

    // ScoreManager.UpdateLastTexts: the newest goes first and the oldest drops off.
    void push_last(int score)
    {
        last[2] = last[1];
        last[1] = last[0];
        last[0] = score;
    }
};

struct Ball {
    float base_deg = 0;   // 0: the down ball, 180: the up ball
    float v = 0;          // 0 on the outer lane, 1 on the inner lane
    BallState state = BallState::ON_OUTER;
    bool queued = false;  // a press waiting for the flip to land
    float scale = 1;      // 0 at a burst, back to 1 as its drops land

    float lane_r() const
    {
        return LANE_OUTER + (LANE_INNER - LANE_OUTER) * v;
    }
};

struct Notch {
    bool on = false;
    float deg = 0;        // its place in the lap, before the lap's rotation
    float dist = NOTCH_DIST[0];
    Pos pos = Pos::ENTER;
    bool level_ended = false;
    bool line = false;    // the best score line rides on it
    bool in_pass[2] = {false, false};
    bool in_box[2] = {false, false};
};

class Game {
public:
    explicit Game(uint32_t seed = 1, Mode mode = Mode::SYMMETRIC) : _rng(seed)
    {
        _mode = mode;
        _balls[0].base_deg = 0;
        _balls[1].base_deg = 180;
        reset_ball_states();
        select_menu_palette();
    }

    /* ---------- what the app reads ---------- */

    Screen screen() const { return _screen; }
    Mode mode() const { return _mode; }
    int score() const { return _score; }
    int level() const { return _level; }
    // The stage whose lap and colors are on screen (level() moves on earlier, when the stage's last notch is
    // introduced): 0 to LEVEL_COUNT - 1.
    int stage() const { return _stage; }
    int introduced() const { return _introduced; }
    const Scores &scores(Mode m) const { return _scores[(int)m]; }
    const Scores &scores() const { return _scores[(int)_mode]; }
    const Palette &palette() const { return *_palette; }
    int palette_group() const { return _palette_group; }
    uint32_t palette_serial() const { return _palette_serial; }  // changes with every color change
    const Ball &ball(int i) const { return _balls[i]; }
    float ball_deg(int i) const { return wrap360(_balls[i].base_deg + _player_angle); }
    const Notch &notch(int i) const { return _notches[i]; }
    float notch_deg(int i) const { return wrap360(_notches[i].deg + _notch_angle); }
    float notch_turns_per_s() const { return _notch_speed; }
    // The burst of ball i (orbit_burst.hpp), in screen px.
    const Burst &burst(int i) const { return _burst[i]; }
    // The camera shake: the whole screen image's offset in whole px (0 when it does not shake).
    int shake_x() const { return _cam.x(); }
    int shake_y() const { return _cam.y(); }
    bool shaking() const { return _cam.on(); }
    // A death plays: drops are out or the screen shakes.
    bool dying() const { return _burst[0].on() || _burst[1].on() || _cam.on(); }
    // Ball i's center on screen in px, not rounded (the game's ring at full size).
    void ball_screen(int i, float *x, float *y) const
    {
        float a = ball_deg(i) * PI / 180.0f;
        *x = SCREEN_CENTER + _balls[i].lane_r() * std::sin(a) * PX_PER_UNIT;
        *y = SCREEN_CENTER + _balls[i].lane_r() * std::cos(a) * PX_PER_UNIT;
    }
    int hits() const { return _hits; }
    // Counters for the sounds: a ball started a flip (the jump sound), a ball burst (the death sound).
    uint32_t flips() const { return _flips; }
    uint32_t bursts() const { return _bursts; }
    int laps() const { return _laps; }
    // True once after the scores changed in a way worth saving (a game over in the top 3, a mode change, the menu).
    bool take_save()
    {
        bool s = _save;
        _save = false;
        return s;
    }

    /* ---------- what the player does ---------- */

    // A flip (touch, First or Last): only while playing (GravityFlip reads it only on the Game screen).
    void press()
    {
        if (_screen == Screen::GAME) {
            _press = true;
        }
    }

    // Play from the menu (StartGameOnButtonPressed). The menu's death, if it still plays, ends at once: the run
    // starts with the balls whole where they are and no drop left.
    void start()
    {
        if (_screen != Screen::MENU) {
            return;
        }
        end_death();
        _screen = Screen::GAME;
        game_started(true);
    }

    // Back to the menu. First on the board (burst): both balls die where they are, each bursting as a hit does,
    // and the drops fly back to that ball's menu place, where it regrows; one shake and one death sound for the
    // two. A ball already bursting from a hit keeps its burst, whose drops now head to its menu place. Without
    // burst (the screen going off, the app closing) a death still playing ends at once: no drop is left behind and
    // the balls are whole in their places.
    void to_menu(bool burst = true)
    {
        if (_screen != Screen::GAME) {
            return;
        }
        float x[2], y[2];
        for (int i = 0; i < 2; i++) {
            ball_screen(i, &x[i], &y[i]);
        }
        _screen = Screen::MENU;
        if (!burst) {
            end_death();
        }
        set_player_speed(0);
        reset_ball_states();
        if (_palette_group != 0) {
            select_menu_palette();
        }
        game_over();
        _save = true;  // the last score
        if (burst) {
            for (int i = 0; i < 2; i++) {
                if (!_burst[i].on()) {
                    burst_ball(i, x[i], y[i]);
                }
            }
            death_effects();
        }
    }

    // The screen went dark (idle): a run in play ends as a normal game over and the menu shows, so waking does
    // not drop the player into the middle of a run. True when it did.
    bool end_run_if_screen_off(bool screen_off)
    {
        if (!screen_off || (_screen != Screen::GAME)) {
            return false;
        }
        to_menu(false);
        return true;
    }

    // The Mode button, on the menu: the up ball moves over to show it.
    void toggle_mode()
    {
        if (_screen != Screen::MENU) {
            return;
        }
        _mode = (_mode == Mode::SYMMETRIC) ? Mode::EQUIDISTANT : Mode::SYMMETRIC;
        set_state(_balls[1], (_mode == Mode::SYMMETRIC) ? BallState::TO_OUTER : BallState::TO_INNER);
        _save = true;
    }

    void set_scores(Mode m, const Scores &s)
    {
        _scores[(int)m] = s;
    }

    // At the app's open: the saved mode (GameManager.Awake reads it before the balls are placed).
    void set_mode(Mode m)
    {
        _mode = m;
        reset_ball_states();
        select_menu_palette();
    }

    // A death still playing ends at once: the drops are gone, every ball is whole, the shake stops. For the menu, a
    // pause and the screen going off (a press during a death must never leave drops behind).
    void end_death()
    {
        for (int i = 0; i < 2; i++) {
            _burst[i].clear();
            _balls[i].scale = 1;
            _burst_dt[i] = 0;
        }
        _cam.stop();
        _cam_dt = 0;
    }

    // For the host tests: notches never hit, so a test can play through every stage.
    void set_no_hits(bool on)
    {
        _no_hits = on;
    }

    // Moves the game on by dt seconds of real time, in steps of at most 1/240 s. A death then moves on by the time
    // since its hit (the whole dt, or what is left of it after the hit), split as the page splits a frame.
    void step(float dt)
    {
        if (dt <= 0) {
            return;
        }
        if (dt > 0.1f) {
            dt = 0.1f;  // a held up board does not jump the balls through notches
        }
        while (dt > 0) {
            float h = (dt > 1.0f / 240) ? 1.0f / 240 : dt;
            _started_now = 0;
            substep(h);
            for (int i = 0; i < 2; i++) {
                if (_burst[i].on() && !(_started_now & (1u << i))) {
                    _burst_dt[i] += h;
                }
            }
            if (_cam.on() && !(_started_now & 4u)) {
                _cam_dt += h;
            }
            dt -= h;
        }
        death_step();
    }

private:
    /* ---------- the balls ---------- */

    void set_state(Ball &b, BallState s)
    {
        if (b.state == s) {
            return;
        }
        b.state = s;
        if ((s == BallState::TO_OUTER) || (s == BallState::TO_INNER)) {
            _flips++;  // GravityFlipped: the jump sound
        }
        if (s == BallState::ON_OUTER) {
            b.v = 0;
        } else if (s == BallState::ON_INNER) {
            b.v = 1;
        }
    }

    // PlayerManager.ResetPlayerStates
    void reset_ball_states()
    {
        set_state(_balls[0], BallState::ON_OUTER);
        set_state(_balls[1], (_mode == Mode::SYMMETRIC) ? BallState::ON_OUTER : BallState::ON_INNER);
        _balls[0].queued = _balls[1].queued = false;
    }

    // GravityFlip.Update
    void flip_update(Ball &b, bool pressed, float dt)
    {
        bool on_outer = b.v == 0;
        bool on_inner = b.v == 1;
        b.queued = b.queued || pressed;
        for (;;) {
            if ((b.state == BallState::ON_OUTER) && b.queued) {
                set_state(b, BallState::TO_INNER);
                b.queued = false;
                continue;
            }
            if ((b.state == BallState::ON_INNER) && b.queued) {
                set_state(b, BallState::TO_OUTER);
                b.queued = false;
                continue;
            }
            if ((b.state == BallState::TO_OUTER) && on_outer) {
                set_state(b, BallState::ON_OUTER);
                continue;
            }
            if ((b.state == BallState::TO_INNER) && on_inner) {
                set_state(b, BallState::ON_INNER);
                continue;
            }
            break;
        }
        if (b.state == BallState::TO_INNER) {
            b.v += FLIP_PER_S * dt;
        } else if (b.state == BallState::TO_OUTER) {
            b.v -= FLIP_PER_S * dt;
        }
        b.v = (b.v < 0) ? 0 : ((b.v > 1) ? 1 : b.v);
    }

    void set_player_speed(float s)
    {
        if (_player_speed != s) {
            _player_speed = s;
            _player_angle = TURN_BASE_DEG;  // RotationManager.Speed resets the angle
        }
    }

    void set_notch_speed(float s)
    {
        if (_notch_speed != s) {
            _notch_speed = s;
            _notch_angle = 0.0f;
        }
    }

    /* ---------- the burst ---------- */

    // The page's Game.step: a frame of dt in ticks of at most 1/120 s. The drops fly back to where the ball is at
    // the end of the frame, which is where the page has it at the frame's last tick (the only one drawn).
    template <typename Tick>
    static void page_frame(float dt, Tick tick)
    {
        while (dt > 1e-6f) {
            float h = (dt < death::TICK_S) ? dt : death::TICK_S;
            tick(h);
            dt -= h;
        }
    }

    void death_step()
    {
        for (int i = 0; i < 2; i++) {
            if (!_burst[i].on()) {
                _burst_dt[i] = 0;
                continue;
            }
            float bx, by;
            ball_screen(i, &bx, &by);
            Burst &b = _burst[i];
            page_frame(_burst_dt[i], [&](float h) { b.tick(h, bx, by); });
            _burst_dt[i] = 0;
            _balls[i].scale = b.ball_scale();
        }
        if (_cam.on()) {
            page_frame(_cam_dt, [&](float h) { _cam.tick(h); });
        }
        _cam_dt = 0;
    }

    // A hit (the page's tuneStart): the ball bursts where it is, a new set of drops from a random source seeded by
    // the game's, the ball is gone until its first drop lands, the screen shakes; the death sound plays.
    void start_burst(int i)
    {
        float x, y;
        ball_screen(i, &x, &y);
        burst_ball(i, x, y);
        death_effects();
    }

    // Ball i bursts at (x, y) px; its drops fly back to wherever the ball is (death_step).
    void burst_ball(int i, float x, float y)
    {
        PageRng drops(_rng.next());
        _burst[i].start(x, y, drops);
        _balls[i].scale = 0;
        _burst_dt[i] = 0;
        _started_now |= (1u << i);
    }

    // Once a death, however many balls burst: the screen shakes and the death sound plays.
    void death_effects()
    {
        _cam.start();
        _cam_dt = 0;
        _started_now |= 4u;
        _bursts++;
    }

    /* ---------- colors ---------- */

    const Palette &random_palette(int group)
    {
        const Group &g = GROUPS[group];
        int index = _rng.range(0, g.count);
        if (index == _previous[group]) {
            index = (index + 1) % g.count;
        }
        _previous[group] = index;
        return g.palettes[index];
    }

    void use_palette(int group)
    {
        _palette = &random_palette(group);
        _palette_group = group;
        _palette_serial++;
    }

    // PaletteSetter.LevelStarted
    void level_started(int level, bool keep_palette = false)
    {
        int g = (level < 0) ? 0 : ((level >= GROUP_COUNT) ? GROUP_COUNT - 1 : level);
        _stage = (level < 0) ? 0 : ((level >= LEVEL_COUNT) ? LEVEL_COUNT - 1 : level);
        if (!keep_palette) {
            use_palette(g);
        }
    }

public:
    // ObstacleManager.GetLevelIndex
    static int level_for_score(int score)
    {
        int idx = 0;
        for (int i = 0; i < LEVEL_COUNT; i++) {
            if (LEVELS[i].score <= score) {
                idx = i;
            } else {
                break;
            }
        }
        return idx;
    }

private:
    // The menu always shows one of the stage 1 color sets (group 0), picked like the game picks within a group.
    void select_menu_palette()
    {
        use_palette(0);
    }

    /* ---------- scores ---------- */

    // ScoreManager.Score: the best scores follow the score up while you play.
    void set_score(int v)
    {
        _score = v;
        Scores &s = _scores[(int)_mode];
        if (v > s.top[2]) {
            _top3_lap = true;
        }
        if (v > s.top[0]) {
            s.top[0] = v;
        } else if (v > s.top[1]) {
            s.top[1] = v;
        } else if (v > s.top[2]) {
            s.top[2] = v;
        }
    }

    /* ---------- the game ---------- */

    void game_over()
    {
        _scores[(int)_mode].push_last(_score);
        if (_top3_lap) {
            _save = true;
        }
        for (Notch &n : _notches) {
            n = Notch();
        }
    }

    // keep_palette: the game starts from the menu and keeps the menu's color set.
    void game_started(bool keep_palette = false)
    {
        set_player_speed(BALL_TURNS_PER_S);
        set_score(0);
        _top3_lap = false;
        _introduced = 0;
        _scene_count = 0;
        _level = 0;
        level_started(_level, keep_palette);
        generate_lap();
        _initial_top = _scores[(int)_mode].top[0];
    }

    // ObstacleManager.GenerateEmptyLap
    void generate_lap()
    {
        const Level &lv = LEVELS[_level];
        set_notch_speed(lv.speed);
        for (int i = 0; i < lv.count; i++) {
            for (Notch &n : _notches) {
                if (!n.on) {
                    n = Notch();
                    n.on = true;
                    n.deg = 180.0f + (360.0f / lv.count) * i;
                    n.dist = NOTCH_DIST[(int)Pos::ENTER];
                    n.pos = Pos::ENTER;
                    _scene_count++;
                    break;
                }
            }
        }
        _laps++;
    }

    void introduce()
    {
        _introduced++;
        if ((_level + 1 < LEVEL_COUNT) && (LEVELS[_level + 1].score == _introduced)) {
            for (Notch &n : _notches) {
                n.level_ended = true;
            }
            _level++;
        }
    }

    // A ball left a notch's pass zone: IncreaseScoreOnObstaclePassed, then Obstacle (in their component order).
    void passed(Notch &n)
    {
        if ((n.pos != Pos::ENTER) && (n.pos != Pos::EXIT)) {
            set_score(_score + 1);
        }
        n.pos = n.level_ended ? Pos::EXIT : (Pos)_rng.range(1, 4);
        if (n.pos != Pos::EXIT) {
            introduce();
        }
        n.line = (_initial_top > 0) && (_introduced == _initial_top + 1) && (n.pos != Pos::EXIT);
    }

    void hit(int ball)
    {
        _hits++;
        start_burst(ball);
        game_over();
        game_started();
    }

    void substep(float dt)
    {
        bool pressed = _press;
        _press = false;
        for (Ball &b : _balls) {
            flip_update(b, pressed, dt);
        }
        if (_player_speed != 0) {
            _player_angle = wrap360(_player_angle + dt * _player_speed * 360.0f);
        }
        if (_screen != Screen::GAME) {
            return;
        }
        if (_notch_speed != 0) {
            _notch_angle = wrap360(_notch_angle + dt * _notch_speed * 360.0f);
        }
        for (Notch &n : _notches) {
            if (!n.on) {
                continue;
            }
            float target = NOTCH_DIST[(int)n.pos];
            float d = target - n.dist;
            float m = NOTCH_SPEED * dt;
            n.dist = (std::fabs(d) <= m) ? target : n.dist + ((d > 0) ? m : -m);
            if ((n.pos == Pos::EXIT) && (n.dist == target)) {
                n.on = false;
                if (--_scene_count == 0) {
                    level_started(_level);
                    generate_lap();
                }
            }
        }
        for (Notch &n : _notches) {
            if (!n.on) {
                continue;
            }
            float nd = wrap360(n.deg + _notch_angle);
            for (int i = 0; i < 2; i++) {
                const Ball &b = _balls[i];
                float rel = ball_deg(i) - nd;
                float rad = BALL_R * b.scale;
                bool box = (b.scale > HIT_MIN_SCALE) && touches_notch(rel, b.lane_r(), rad, n.dist);
                bool pass = in_pass_zone(rel, b.lane_r(), rad);
                bool hit_now = box && !n.in_box[i];
                bool left = !pass && n.in_pass[i];
                n.in_box[i] = box;
                n.in_pass[i] = pass;
                if (hit_now && !_no_hits) {
                    hit(i);
                    return;
                }
                if (left) {
                    passed(n);
                }
            }
        }
    }

    Rng _rng;
    Screen _screen = Screen::MENU;
    Mode _mode = Mode::SYMMETRIC;
    Ball _balls[2];
    Notch _notches[MAX_NOTCHES];
    Scores _scores[2];
    const Palette *_palette = &GROUP_0[0];
    int _palette_group = 0;
    uint32_t _palette_serial = 0;
    int _previous[GROUP_COUNT] = {-1, -1, -1, -1, -1, -1, -1};
    float _player_speed = 0;
    float _player_angle = TURN_BASE_DEG;
    float _notch_speed = 0;
    float _notch_angle = 0.0f;
    int _score = 0;
    bool _top3_lap = false;
    int _initial_top = 0;
    int _introduced = 0;
    int _scene_count = 0;
    int _level = 0;
    int _stage = 0;
    bool _press = false;
    bool _save = false;
    bool _no_hits = false;
    Burst _burst[2];
    CamShake _cam;
    float _burst_dt[2] = {0, 0};  // time since the burst last moved, not counting the step of its hit
    float _cam_dt = 0;
    uint32_t _started_now = 0;     // what started in this step: bit 0 and 1 a burst, bit 2 the shake
    int _hits = 0;
    int _laps = 0;
    uint32_t _flips = 0;
    uint32_t _bursts = 0;
};

} // namespace orbit
