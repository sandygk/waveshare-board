#pragma once

#include <cmath>
#include <cstdint>

// Sandy's tuned death for Orbit Duet: the death tuner page's model ($BENCH_PAGES_DIR/orbit-duet-death-tuner, its
// settings.json of 2026-12-04), step for step. The ball that hits bursts into 15 drops that fly out, slow down,
// bounce off the screen's rounded edge and fly back to the ball while it keeps riding; the ball regrows as they
// land; the whole screen image shakes for 0.1 s. Everything is in screen px (480 x 480, y down). The page's
// functions it follows: tuner.js makeWave, dropsTick, screenClamp and camTick, and engine.js makeRng (the random
// source, so a seed gives the page's drops) and Game.step (at most 1/120 s a tick). Host tested against the page
// itself (test/host/orbit_death_reference.js writes test/host/orbit_death_reference.inc for test_orbit.cpp).
namespace orbit {

namespace death {
constexpr int DROPS = 15;
constexpr float SPEED_MIN = 40.0f;  // px/s at the start, random in this range (the page's two sliders are swapped)
constexpr float SPEED_MAX = 320.0f;
constexpr float DAMPING = 1.5f;     // each tick: speed *= exp(-1.5 dt)
constexpr float RAD_MIN = 3.57f;    // px, random in this range (swapped on the page too)
constexpr float RAD_MAX = 3.67f;
constexpr float SPREAD = 0.23f;     // s: drop k flies until SPREAD + k STAGGER, then returns over BACK
constexpr float STAGGER = 0.016f;
constexpr float BACK = 0.24f;
constexpr float EASE = 2.0f;        // the return's progress is u^EASE
constexpr float EDGE_BOUNCE = 0.6f;  // the band is off: drops fly free and rebound off the screen's edge
constexpr float REGROW_FROM = 0.1f;  // the ball's size once its first drop lands, then up to 1 as they land
constexpr float FADE = 0.3f;         // a drop's opacity on the way back: 1 - FADE u
constexpr float SCREEN_PX = 480.0f;
constexpr float CORNER_PX = 95.0f;   // the page's rounded screen corners
// The camera shake: the whole screen image moves, the strip it uncovers at the edge is black.
constexpr float CAM_PX = 3.0f;
constexpr float CAM_S = 0.1f;
constexpr float CAM_RATE = 30.0f;    // a new offset 30 times a second
constexpr float CAM_DECAY = 1.0f;    // its size fades to nothing by the end
constexpr uint32_t CAM_SEED = 0x5eed;  // the page starts each shake from this seed
constexpr float TICK_S = 1.0f / 120;   // the page's engine moves at most 1/120 s a tick
constexpr float TAU = 6.28318530717959f;
// The last drop lands (and the ball is whole) this long after the hit: 0.694 s.
constexpr float LENGTH_S = SPREAD + (DROPS - 1) * STAGGER + BACK;
} // namespace death

// engine.js makeRng: xorshift32, a number in [0, 1).
class PageRng {
public:
    explicit PageRng(uint32_t seed = 7) : _s(seed ? seed : 0x9e3779b9u) {}
    double next()
    {
        _s ^= _s << 13;
        _s ^= _s >> 17;
        _s ^= _s << 5;
        return (double)_s / 4294967296.0;
    }

private:
    uint32_t _s;
};

// Math.round: halves go up (-2.5 is -2).
inline int js_round(double v)
{
    return (int)std::floor(v + 0.5);
}

struct Drop {
    float x = 0, y = 0;    // px
    float vx = 0, vy = 0;  // px/s
    float rad = 0;         // px
    float back = 0;        // s after the hit: it starts back to the ball
    float sx = 0, sy = 0;  // where it was when it started back
    float u = 0;           // the return's progress, 0 to 1
    bool home = false;     // landed on the ball: no longer drawn
};

// tuner.js screenClamp, band off: the drop stays inside the 480 x 480 screen with its 95 px rounded corners, less
// its radius; at that edge, while moving past it, its speed is reflected on the edge's normal, scaled by e.
inline void screen_clamp(Drop &d, float e)
{
    const float R = death::CORNER_PX;
    const float W = death::SCREEN_PX;
    float lo = d.rad;
    float hi = W - d.rad;
    float cr = R - d.rad;
    bool in_cx = (d.x < R) || (d.x > W - R);
    bool in_cy = (d.y < R) || (d.y > W - R);
    float cx = (d.x < R) ? R : (W - R);
    float cy = (d.y < R) ? R : (W - R);
    float nx = 0;
    float ny = 0;
    if (in_cx && in_cy) {
        float dx = d.x - cx;
        float dy = d.y - cy;
        float dist = std::hypot(dx, dy);
        if (dist > cr) {
            nx = dx / dist;
            ny = dy / dist;
            d.x = cx + nx * cr;
            d.y = cy + ny * cr;
        }
    } else {
        if (d.x < lo) {
            d.x = lo;
            nx = -1;
        } else if (d.x > hi) {
            d.x = hi;
            nx = 1;
        }
        if (d.y < lo) {
            d.y = lo;
            ny = -1;
        } else if (d.y > hi) {
            d.y = hi;
            ny = 1;
        }
    }
    if ((nx != 0) || (ny != 0)) {
        float n = std::hypot(nx, ny);
        nx /= n;
        ny /= n;
        float vn = d.vx * nx + d.vy * ny;
        if (vn > 0) {
            d.vx -= (1 + e) * vn * nx;
            d.vy -= (1 + e) * vn * ny;
        }
    }
}

// One ball's burst (tuner.js makeWave and dropsTick, one wave).
class Burst {
public:
    bool on() const { return _on; }
    float t() const { return _t; }
    const Drop &drop(int k) const { return _drops[k]; }
    // Drawn: it is out and has not landed yet.
    bool shown(int k) const { return _on && !_drops[k].home; }
    float opacity(int k) const { return 1.0f - death::FADE * _drops[k].u; }
    // The ball's size: 0 until the first drop lands, then REGROW_FROM up to 1 as they land; 1 when over.
    float ball_scale() const { return _scale; }

    // makeWave: drop k leaves at the angle (k + 0.2 + 0.6 r) / 15 of a turn, three random numbers each (the
    // angle, the speed, the radius), in that order.
    void start(float x, float y, PageRng &rng)
    {
        using namespace death;
        for (int k = 0; k < DROPS; k++) {
            Drop &d = _drops[k];
            float a = (float)((k + 0.2 + 0.6 * rng.next()) / DROPS * TAU);
            float sp = (float)(SPEED_MIN + (SPEED_MAX - SPEED_MIN) * rng.next());
            d = Drop();
            d.x = d.sx = x;
            d.y = d.sy = y;
            d.vx = std::cos(a) * sp;
            d.vy = std::sin(a) * sp;
            d.rad = (float)(RAD_MIN + (RAD_MAX - RAD_MIN) * rng.next());
            d.back = SPREAD + k * STAGGER;
        }
        _t = 0;
        _scale = 0;
        _on = true;
    }

    // Over at once: no drop left, the ball whole.
    void clear()
    {
        _on = false;
        _scale = 1;
    }

    // dropsTick: h seconds more, the ball now at (bx, by). Flying: damped, moved, kept on the screen. Returning:
    // from where it started back to the ball's current place with the progress u^EASE.
    void tick(float h, float bx, float by)
    {
        using namespace death;
        if (!_on) {
            return;
        }
        _t += h;
        int home = 0;
        float k = std::exp(-DAMPING * h);
        for (Drop &d : _drops) {
            if (d.home) {
                home++;
                continue;
            }
            if (_t < d.back) {
                d.vx *= k;
                d.vy *= k;
                d.x += d.vx * h;
                d.y += d.vy * h;
                screen_clamp(d, EDGE_BOUNCE);
                d.sx = d.x;
                d.sy = d.y;
            } else {
                float u = (_t - d.back) / BACK;
                u = (u < 0) ? 0 : ((u > 1) ? 1 : u);
                float e = std::pow(u, EASE);
                d.u = u;
                d.x = d.sx + (bx - d.sx) * e;
                d.y = d.sy + (by - d.sy) * e;
                if (u >= 1) {
                    d.home = true;
                    home++;
                }
            }
        }
        _scale = home ? REGROW_FROM + (1 - REGROW_FROM) * home / DROPS : 0;
        if (home == DROPS) {
            clear();
        }
    }

private:
    Drop _drops[death::DROPS];
    float _t = 0;
    float _scale = 1;
    bool _on = false;
};

// camTick: whole pixel offsets of the whole screen image, a new one every 1 / CAM_RATE s while the shake lasts:
// x = round(+-amp (0.6 + 0.4 r)) with the sign alternating, y = round((2 r - 1) amp), amp = CAM_PX (1 - CAM_DECAY
// t / CAM_S), t the time of the tick that starts the step. Each shake starts its random numbers from CAM_SEED.
class CamShake {
public:
    bool on() const { return _on; }
    int x() const { return _ox; }
    int y() const { return _oy; }

    void start()
    {
        _on = true;
        _t = 0;
        _step = -1;
        _ox = _oy = 0;
        _rng = PageRng(death::CAM_SEED);
    }

    void stop()
    {
        _on = false;
        _ox = _oy = 0;
    }

    void tick(float h)
    {
        using namespace death;
        if (!_on) {
            return;
        }
        _t += h;
        if (_t >= CAM_S) {
            stop();
            return;
        }
        int step = (int)std::floor(_t * CAM_RATE);
        if (step != _step) {
            _step = step;
            double amp = CAM_PX * (1.0 - CAM_DECAY * _t / CAM_S);
            double sgn = (step % 2) ? -1.0 : 1.0;
            _ox = js_round(sgn * amp * (0.6 + 0.4 * _rng.next()));
            _oy = js_round((_rng.next() * 2 - 1) * amp);
        }
    }

private:
    PageRng _rng{death::CAM_SEED};
    float _t = 0;
    int _step = -1;
    int _ox = 0;
    int _oy = 0;
    bool _on = false;
};

} // namespace orbit
