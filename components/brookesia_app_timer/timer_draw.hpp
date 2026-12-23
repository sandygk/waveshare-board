#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

// The Timer's pictures, drawn without LVGL: the progress ring along the screen's rounded square edge, the
// controls row, and the digits with a soft shadow. Everything is gray on transparent, so a pixel is a gray
// level and an alpha. A Canvas writes into the player's overlay format (RGB565, alpha 0..32 and the
// per row spans) or LVGL's RGB565A8 (alpha 0..255), so the same drawing serves both.

namespace esp_brookesia::apps::timer {

constexpr int SCREEN = 480;

struct Canvas {
    int x = 0;  // screen position of the top left pixel
    int y = 0;
    int w = 0;
    int h = 0;
    uint16_t *color = nullptr;  // w * h native RGB565
    uint8_t *alpha = nullptr;   // w * h, 0..alpha_max
    uint16_t *span = nullptr;   // optional: 2 per row, first and one past the last column with alpha
    int alpha_max = 255;

    // gray and a are 0..255, straight alpha.
    void put(int px, int py, int gray, int a)
    {
        size_t i = (size_t)py * w + px;
        int g = (gray < 0) ? 0 : ((gray > 255) ? 255 : gray);
        color[i] = (uint16_t)(((g >> 3) << 11) | ((g >> 2) << 5) | (g >> 3));
        alpha[i] = (uint8_t)((a * alpha_max + 127) / 255);
    }

    void clear()
    {
        memset(color, 0, (size_t)w * h * sizeof(uint16_t));
        memset(alpha, 0, (size_t)w * h);
    }

    void finish_spans()
    {
        if (span == nullptr) {
            return;
        }
        for (int row = 0; row < h; row++) {
            const uint8_t *a = alpha + (size_t)row * w;
            int first = w;
            int end = 0;
            for (int col = 0; col < w; col++) {
                if (a[col] != 0) {
                    if (col < first) {
                        first = col;
                    }
                    end = col + 1;
                }
            }
            span[2 * row] = (uint16_t)((first < end) ? first : 0);
            span[2 * row + 1] = (uint16_t)end;
        }
    }
};

inline float clamp01(float v)
{
    return (v < 0.0f) ? 0.0f : ((v > 1.0f) ? 1.0f : v);
}

// The ring's center line: a rounded square inset from the screen edge, the shape of the glass corners
// (whose visible edge is about a 74 px round corner) moved in so the ring stays fully visible. The path
// starts at 12 o'clock (top center) and runs clockwise; t is the distance along it in pixels.
struct RingGeometry {
    float inset = 20.0f;
    float radius = 56.0f;

    float half() const
    {
        return SCREEN / 2.0f - inset;
    }

    float straight() const  // half the inner square: corner centers sit at the center +- this
    {
        return half() - radius;
    }

    float corner_len() const
    {
        return radius * (float)M_PI / 2.0f;
    }

    float length() const
    {
        return 8.0f * straight() + 4.0f * corner_len();
    }

    // The point at distance t along the path, screen coordinates.
    void point_at(float t, float *px, float *py) const
    {
        const float c = SCREEN / 2.0f;
        const float a = straight();
        const float r = radius;
        const float q = corner_len();
        float L = length();
        t = fmodf(t, L);
        if (t < 0) {
            t += L;
        }
        float x = 0;
        float y = 0;
        if (t < a) {                       // top, right half
            x = t;
            y = -a - r;
        } else if ((t -= a) < q) {         // top right corner
            float phi = t / r;
            x = a + r * sinf(phi);
            y = -a - r * cosf(phi);
        } else if ((t -= q) < 2 * a) {     // right side, down
            x = a + r;
            y = -a + t;
        } else if ((t -= 2 * a) < q) {     // bottom right corner
            float phi = t / r;
            x = a + r * cosf(phi);
            y = a + r * sinf(phi);
        } else if ((t -= q) < 2 * a) {     // bottom, to the left
            x = a - t;
            y = a + r;
        } else if ((t -= 2 * a) < q) {     // bottom left corner
            float phi = t / r;
            x = -a - r * sinf(phi);
            y = a + r * cosf(phi);
        } else if ((t -= q) < 2 * a) {     // left side, up
            x = -a - r;
            y = a - t;
        } else if ((t -= 2 * a) < q) {     // top left corner
            float phi = t / r;
            x = -a - r * cosf(phi);
            y = -a - r * sinf(phi);
        } else {                           // top, left half, back to 12 o'clock
            t -= q;
            x = -a + t;
            y = -a - r;
        }
        *px = c + x;
        *py = c + y;
    }

    // For a screen point: the signed distance to the center line (out is positive) and the path
    // position of the nearest point. False when the point is deep inside (more than the radius in).
    bool locate(float px, float py, float *dist, float *t) const
    {
        const float c = SCREEN / 2.0f;
        const float a = straight();
        const float r = radius;
        const float q = corner_len();
        float qx = px - c;
        float qy = py - c;
        float kx = (qx < -a) ? -a : ((qx > a) ? a : qx);
        float ky = (qy < -a) ? -a : ((qy > a) ? a : qy);
        float vx = qx - kx;
        float vy = qy - ky;
        if ((vx == 0.0f) && (vy == 0.0f)) {
            return false;
        }
        if (vx == 0.0f) {
            *dist = fabsf(vy) - r;
            *t = (vy < 0) ? ((qx >= 0) ? qx : length() + qx) : (3 * a + 2 * q + (a - qx));
            return true;
        }
        if (vy == 0.0f) {
            *dist = fabsf(vx) - r;
            *t = (vx > 0) ? (a + q + (qy + a)) : (5 * a + 3 * q + (a - qy));
            return true;
        }
        *dist = sqrtf(vx * vx + vy * vy) - r;
        if ((vx > 0) && (vy < 0)) {
            *t = a + r * atan2f(vx, -vy);
        } else if ((vx > 0) && (vy > 0)) {
            *t = 3 * a + q + r * atan2f(vy, vx);
        } else if ((vx < 0) && (vy > 0)) {
            *t = 5 * a + 2 * q + r * atan2f(-vx, vy);
        } else {
            *t = 7 * a + 3 * q + r * atan2f(-vy, -vx);
        }
        return true;
    }

    // locate for a point within reach of the center line only: false when the point is farther (or deep
    // inside), and then the path position is never worked out, which is most of the cost.
    bool locate_near(float px, float py, float reach, float *dist, float *t) const
    {
        const float c = SCREEN / 2.0f;
        const float a = straight();
        const float r = radius;
        const float q = corner_len();
        float qx = px - c;
        float qy = py - c;
        float kx = (qx < -a) ? -a : ((qx > a) ? a : qx);
        float ky = (qy < -a) ? -a : ((qy > a) ? a : qy);
        float vx = qx - kx;
        float vy = qy - ky;
        if ((vx == 0.0f) && (vy == 0.0f)) {
            return false;
        }
        if (vx == 0.0f) {
            *dist = fabsf(vy) - r;
            if (fabsf(*dist) > reach) {
                return false;
            }
            *t = (vy < 0) ? ((qx >= 0) ? qx : length() + qx) : (3 * a + 2 * q + (a - qx));
            return true;
        }
        if (vy == 0.0f) {
            *dist = fabsf(vx) - r;
            if (fabsf(*dist) > reach) {
                return false;
            }
            *t = (vx > 0) ? (a + q + (qy + a)) : (5 * a + 3 * q + (a - qy));
            return true;
        }
        *dist = sqrtf(vx * vx + vy * vy) - r;
        if (fabsf(*dist) > reach) {
            return false;
        }
        if ((vx > 0) && (vy < 0)) {
            *t = a + r * atan2f(vx, -vy);
        } else if ((vx > 0) && (vy > 0)) {
            *t = 3 * a + q + r * atan2f(vy, vx);
        } else if ((vx < 0) && (vy > 0)) {
            *t = 5 * a + 2 * q + r * atan2f(-vx, vy);
        } else {
            *t = 7 * a + 3 * q + r * atan2f(-vy, -vx);
        }
        return true;
    }
};

struct RingStyle {
    float width = 12.0f;
    float fill_alpha = 0.9f;    // white
    float track_alpha = 0.4f;   // black, under the whole ring
    float glow_px = 0.0f;       // white glow past the fill's edges (ringing)
    float glow_alpha = 0.0f;
    bool start_tick = false;    // a short mark across the ring at 12 o'clock
};

// The design's looks: running, paused and set use the same ring; ringing is thicker with a glow.
inline RingStyle ring_style_normal()
{
    return RingStyle{};
}

inline RingStyle ring_style_ringing()
{
    RingStyle s;
    s.width = 20.0f;
    s.fill_alpha = 1.0f;
    s.glow_px = 8.0f;
    s.glow_alpha = 0.45f;
    return s;
}

// The 12 o'clock mark: 4 x 28 px, white at 80 %, centered on the ring's top.
constexpr float TICK_W = 4.0f;
constexpr float TICK_H = 28.0f;
constexpr float TICK_ALPHA = 0.8f;

// How far past the center line the ring draws anything, in pixels.
inline float ring_reach(const RingStyle &s)
{
    float r = s.width / 2.0f + s.glow_px + 1.0f;
    if (s.start_tick) {
        r = fmaxf(r, TICK_H / 2.0f + 1.0f);
    }
    return r;
}

// Draws the part of the ring that falls in the canvas. fraction is the time gone over the ring's scale:
// the white arc covers the path from 12 o'clock clockwise to fraction of the way round, with round ends.
inline void draw_ring(Canvas &cv, const RingGeometry &g, const RingStyle &s, float fraction)
{
    fraction = clamp01(fraction);
    const float L = g.length();
    const float end_t = fraction * L;
    const bool full = fraction >= 0.9995f;
    float sx = 0;
    float sy = 0;
    float ex = 0;
    float ey = 0;
    g.point_at(0.0f, &sx, &sy);
    g.point_at(end_t, &ex, &ey);
    const float hw = s.width / 2.0f;
    const float reach = ring_reach(s);
    const float tick_cx = SCREEN / 2.0f;
    const float tick_cy = g.inset;
    // Past this distance from either round end, an end adds nothing (no fill, no glow), so the two
    // distances are worked out only for points nearer than that. Squared, with a pixel to spare.
    const float end_reach = fmaxf(hw + 0.5f, hw + s.glow_px) + 1.0f;
    const float end_reach2 = end_reach * end_reach;
    cv.clear();
    for (int row = 0; row < cv.h; row++) {
        float py = cv.y + row + 0.5f;
        for (int col = 0; col < cv.w; col++) {
            float px = cv.x + col + 0.5f;
            float d = 0;
            float t = 0;
            if (!g.locate_near(px, py, reach, &d, &t)) {
                continue;
            }
            float track = s.track_alpha * clamp01(hw + 0.5f - fabsf(d));
            float dist = fabsf(d);
            if (!full && (fraction <= 0.0f)) {
                dist = 1e9f;
            } else if (!full && (t > end_t)) {
                float x0 = px - sx;
                float y0 = py - sy;
                float x1 = px - ex;
                float y1 = py - ey;
                if ((x0 * x0 + y0 * y0 < end_reach2) || (x1 * x1 + y1 * y1 < end_reach2)) {
                    float d0 = hypotf(px - sx, py - sy);
                    float d1 = hypotf(px - ex, py - ey);
                    dist = fminf(d0, d1);
                } else {
                    dist = 1e9f;
                }
            }
            float fill = s.fill_alpha * clamp01(hw + 0.5f - dist);
            if (s.glow_px > 0.0f) {
                float k = clamp01(1.0f - (dist - hw) / s.glow_px);
                float glow = s.glow_alpha * k * k;
                fill = fill + glow * (1.0f - fill);
            }
            float a = fill + track * (1.0f - fill);
            float gray = (a > 0.0f) ? (255.0f * fill / a) : 0.0f;
            if (s.start_tick && (fabsf(px - tick_cx) < TICK_W / 2.0f + 0.5f)) {
                // A capsule, TICK_W wide and TICK_H tall, on top. Farther across than half its width plus
                // half a pixel it adds nothing.
                float dx = fabsf(px - tick_cx);
                float dy = fmaxf(fabsf(py - tick_cy) - (TICK_H - TICK_W) / 2.0f, 0.0f);
                float sd = hypotf(dx, dy) - TICK_W / 2.0f;
                float k = TICK_ALPHA * clamp01(0.5f - sd);
                if (k > 0.0f) {
                    float a2 = k + a * (1.0f - k);
                    gray = (255.0f * k + gray * a * (1.0f - k)) / a2;
                    a = a2;
                }
            }
            if (a > 0.0f) {
                cv.put(col, row, (int)(gray + 0.5f), (int)(a * 255.0f + 0.5f));
            }
        }
    }
    cv.finish_spans();
}

// The four strips the ring is drawn in, so no picture holds the empty middle of the screen: top and
// bottom full width, left and right between them. STRIP covers the thick ringing ring and its glow,
// also inside the corners.
constexpr int RING_STRIP = 52;
constexpr int RING_STRIPS = 4;

struct Rect {
    int x;
    int y;
    int w;
    int h;
};

inline Rect ring_strip(int i)
{
    switch (i) {
    case 0:
        return {0, 0, SCREEN, RING_STRIP};
    case 1:
        return {SCREEN - RING_STRIP, RING_STRIP, RING_STRIP, SCREEN - 2 * RING_STRIP};
    case 2:
        return {0, SCREEN - RING_STRIP, SCREEN, RING_STRIP};
    default:
        return {0, RING_STRIP, RING_STRIP, SCREEN - 2 * RING_STRIP};
    }
}

inline bool rect_near(const Rect &r, float x, float y, float margin)
{
    return (x >= r.x - margin) && (x < r.x + r.w + margin) && (y >= r.y - margin) && (y < r.y + r.h + margin);
}

// Which strips need drawing again when the arc's end moves from old_fraction to new_fraction with the
// same style: the ones near either end, or all of them when the end jumped far (a key) or one of the two
// is full or empty (the round ends appear or go). Bit i is strip i.
inline unsigned ring_strips_to_redraw(const RingGeometry &g, const RingStyle &s, float old_fraction, float new_fraction)
{
    const unsigned all = (1u << RING_STRIPS) - 1;
    float L = g.length();
    if ((fabsf(new_fraction - old_fraction) * L > 60.0f) || (old_fraction >= 0.9995f) || (new_fraction >= 0.9995f) ||
            (old_fraction <= 0.0f) || (new_fraction <= 0.0f)) {
        return all;
    }
    float ox = 0;
    float oy = 0;
    float nx = 0;
    float ny = 0;
    g.point_at(old_fraction * L, &ox, &oy);
    g.point_at(new_fraction * L, &nx, &ny);
    float m = ring_reach(s) + 2.0f;
    unsigned mask = 0;
    for (int i = 0; i < RING_STRIPS; i++) {
        Rect r = ring_strip(i);
        if (rect_near(r, ox, oy, m) || rect_near(r, nx, ny, m)) {
            mask |= 1u << i;
        }
    }
    return mask;
}

// The five controls on one line under the digits, ‹ − play + ›: previous and next video as bare chevrons far out
// at the sides, muted; play (an outlined triangle) or pause (two bars) in the middle, full white; − and + between,
// full white, in the play triangle's stroke and about its size. Thin strokes with a soft dark shadow, no
// backgrounds or circles. Drawn in one picture; what is drawn follows ButtonsLook.
constexpr float BTN_STROKE = 3.0f;
constexpr float BTN_BAR_STROKE = 6.0f;  // the pause bars
constexpr float BTN_CIRCLE_D = 72.0f;
constexpr float BTN_CHEV_W = 24.0f;
constexpr float BTN_CHEV_H = 48.0f;
constexpr float BTN_GLYPH = 30.0f;      // the triangle's and the bars' height inside the circle
constexpr float BTN_SIDE_GAIN = 0.6f;   // the chevrons are 60 percent white
constexpr float BTN_PM_SIZE = 24.0f;    // the width of − and +, and the height of +

struct ButtonsLook {
    bool pause_icon = false;  // the middle button shows two bars (running) instead of the play triangle
    bool show_sides = true;   // the previous and next chevrons
    bool show_steps = true;   // − and +
    bool show_middle = true;
};

struct ButtonsGeom {
    float cx_prev;
    float cx_minus;
    float cx_mid;
    float cx_plus;
    float cx_next;
    float cy;
};

struct Seg {
    float x0;
    float y0;
    float x1;
    float y1;
};

inline float seg_dist(float px, float py, const Seg &s)
{
    float dx = s.x1 - s.x0;
    float dy = s.y1 - s.y0;
    float len2 = dx * dx + dy * dy;
    float t = (len2 > 0.0f) ? ((px - s.x0) * dx + (py - s.y0) * dy) / len2 : 0.0f;
    t = clamp01(t);
    return hypotf(px - (s.x0 + t * dx), py - (s.y0 + t * dy));
}

// One stroked shape: line segments (round caps) and an optional circle outline, drawn with `stroke` width and
// scaled by `gain` (1 = white).
struct Shape {
    Seg segs[4];
    int n = 0;
    float cx = 0;      // the circle's center and radius (to the stroke's center line); r 0: no circle
    float cy = 0;
    float r = 0;
    float stroke = BTN_STROKE;
    float gain = 1.0f;
    float x_min = 0;   // the shape's box, to skip pixels far from it
    float x_max = 0;
    float y_min = 0;
    float y_max = 0;

    void add(float x0, float y0, float x1, float y1)
    {
        segs[n++] = {x0, y0, x1, y1};
    }

    float dist(float px, float py) const
    {
        float d = 1e9f;
        for (int i = 0; i < n; i++) {
            d = fminf(d, seg_dist(px, py, segs[i]));
        }
        if (r > 0.0f) {
            d = fminf(d, fabsf(hypotf(px - cx, py - cy) - r));
        }
        return d;
    }
};

// A chevron: points left (previous) or right (next), W x H, centered on (cx, cy).
inline Shape make_chevron(bool left, float cx, float cy)
{
    Shape sh;
    float d = left ? 1.0f : -1.0f;
    float tip = cx - d * BTN_CHEV_W / 2.0f;
    float back = cx + d * BTN_CHEV_W / 2.0f;
    sh.add(back, cy - BTN_CHEV_H / 2.0f, tip, cy);
    sh.add(tip, cy, back, cy + BTN_CHEV_H / 2.0f);
    sh.gain = BTN_SIDE_GAIN;
    sh.x_min = cx - BTN_CHEV_W / 2.0f;
    sh.x_max = cx + BTN_CHEV_W / 2.0f;
    sh.y_min = cy - BTN_CHEV_H / 2.0f;
    sh.y_max = cy + BTN_CHEV_H / 2.0f;
    return sh;
}

// The circle with the play triangle inside.
inline Shape make_play_circle(float cx, float cy)
{
    Shape sh;
    float h = BTN_GLYPH / 2.0f;
    float x = cx + 1.5f;  // the triangle's weight sits right of its box
    sh.add(x + h * 0.85f, cy, x - h * 0.7f, cy - h);
    sh.add(x - h * 0.7f, cy - h, x - h * 0.7f, cy + h);
    sh.add(x - h * 0.7f, cy + h, x + h * 0.85f, cy);
    sh.cx = cx;
    sh.cy = cy;
    sh.x_min = cx - BTN_CIRCLE_D / 2.0f;
    sh.x_max = cx + BTN_CIRCLE_D / 2.0f;
    sh.y_min = cy - BTN_CIRCLE_D / 2.0f;
    sh.y_max = cy + BTN_CIRCLE_D / 2.0f;
    return sh;
}

// The circle with the two pause bars inside. The bars are strokes BTN_BAR_STROKE wide with round caps, so the
// shape has two strokes widths: the circle is a second Shape.
inline Shape make_pause_bars(float cx, float cy)
{
    Shape sh;
    float h = BTN_GLYPH / 2.0f - BTN_BAR_STROKE / 2.0f;
    sh.add(cx - 6.0f, cy - h, cx - 6.0f, cy + h);
    sh.add(cx + 6.0f, cy - h, cx + 6.0f, cy + h);
    sh.stroke = BTN_BAR_STROKE;
    sh.x_min = cx - 10.0f;
    sh.x_max = cx + 10.0f;
    sh.y_min = cy - BTN_GLYPH / 2.0f;
    sh.y_max = cy + BTN_GLYPH / 2.0f;
    return sh;
}

// − (plus false) or +: a thin horizontal stroke, and for + a vertical one through it, BTN_PM_SIZE long from cap
// end to cap end, in the play triangle's stroke.
inline Shape make_step(bool plus, float cx, float cy)
{
    Shape sh;
    float h = BTN_PM_SIZE / 2.0f - BTN_STROKE / 2.0f;
    sh.add(cx - h, cy, cx + h, cy);
    if (plus) {
        sh.add(cx, cy - h, cx, cy + h);
    }
    sh.x_min = cx - BTN_PM_SIZE / 2.0f;
    sh.x_max = cx + BTN_PM_SIZE / 2.0f;
    sh.y_min = cy - (plus ? BTN_PM_SIZE / 2.0f : BTN_STROKE / 2.0f);
    sh.y_max = cy + (plus ? BTN_PM_SIZE / 2.0f : BTN_STROKE / 2.0f);
    return sh;
}

inline Shape make_circle_only(float cx, float cy)
{
    Shape sh;
    sh.cx = cx;
    sh.cy = cy;
    sh.r = BTN_CIRCLE_D / 2.0f - BTN_STROKE / 2.0f;
    sh.x_min = cx - BTN_CIRCLE_D / 2.0f;
    sh.x_max = cx + BTN_CIRCLE_D / 2.0f;
    sh.y_min = cy - BTN_CIRCLE_D / 2.0f;
    sh.y_max = cy + BTN_CIRCLE_D / 2.0f;
    return sh;
}

inline void draw_buttons(Canvas &cv, const ButtonsGeom &g, const ButtonsLook &look)
{
    cv.clear();
    Shape shapes[5];
    int n = 0;
    if (look.show_sides) {
        shapes[n++] = make_chevron(true, g.cx_prev, g.cy);
        shapes[n++] = make_chevron(false, g.cx_next, g.cy);
    }
    if (look.show_steps) {
        shapes[n++] = make_step(false, g.cx_minus, g.cy);
        shapes[n++] = make_step(true, g.cx_plus, g.cy);
    }
    if (look.show_middle) {
        if (look.pause_icon) {
            shapes[n++] = make_pause_bars(g.cx_mid, g.cy);
        } else {
            shapes[n++] = make_play_circle(g.cx_mid, g.cy);
        }
    }
    const float pad = 10.0f;  // the shadow reaches this far
    for (int row = 0; row < cv.h; row++) {
        float py = row + 0.5f;
        for (int col = 0; col < cv.w; col++) {
            float px = col + 0.5f;
            float gray_acc = 0.0f;   // premultiplied
            float a_acc = 0.0f;
            for (int i = 0; i < n; i++) {
                const Shape &sh = shapes[i];
                if ((px < sh.x_min - pad) || (px > sh.x_max + pad) || (py < sh.y_min - pad) || (py > sh.y_max + pad)) {
                    continue;
                }
                float hw = sh.stroke / 2.0f;
                float d = sh.dist(px, py);
                float line = sh.gain * clamp01(hw + 0.5f - d);
                float ds = sh.dist(px, py - 2.0f);
                float k = clamp01(1.0f - (ds - hw) / 6.0f);
                float shadow = 0.45f * k * k;
                // The shadow first (black), then the line over it, over what is already there.
                float sa = shadow;
                gray_acc = gray_acc * (1.0f - sa);
                a_acc = sa + a_acc * (1.0f - sa);
                gray_acc = 255.0f * line + gray_acc * (1.0f - line);
                a_acc = line + a_acc * (1.0f - line);
            }
            if (a_acc > 0.0f) {
                cv.put(col, row, (int)(gray_acc / a_acc + 0.5f), (int)(a_acc * 255.0f + 0.5f));
            }
        }
    }
    cv.finish_spans();
}

// One glyph of a 4 bit per pixel LVGL bitmap font (lv_font_fmt_txt, plain bitmaps, rows packed without
// padding, high nibble first, as tools/make_font.py writes them).
struct GlyphBitmap {
    int adv_16 = 0;  // advance in 1/16 px
    int box_w = 0;
    int box_h = 0;
    int ofs_x = 0;
    int ofs_y = 0;   // bottom of the box above the baseline
    const uint8_t *bits = nullptr;
};

using GlyphLookup = bool (*)(void *ctx, char c, GlyphBitmap *out);

struct TextShadow {
    int offset_y = 2;
    int blur = 6;           // box blur radius, run twice
    float opacity = 0.65f;
};

// The width of text in pixels.
inline int text_width(const char *text, GlyphLookup lookup, void *ctx)
{
    int adv = 0;
    for (const char *p = text; *p != '\0'; p++) {
        GlyphBitmap gb;
        if (lookup(ctx, *p, &gb)) {
            adv += gb.adv_16;
        }
    }
    return (adv + 8) / 16;
}

// Blurs n values in place with a box of radius r. tmp holds n values.
inline void box_blur_line(uint16_t *v, int n, int stride, int r, uint16_t *tmp)
{
    for (int i = 0; i < n; i++) {
        tmp[i] = v[(size_t)i * stride];
    }
    int sum = 0;
    for (int i = -r; i <= r; i++) {
        int j = (i < 0) ? -1 : i;
        sum += (j >= 0 && j < n) ? tmp[j] : 0;
    }
    int win = 2 * r + 1;
    for (int i = 0; i < n; i++) {
        v[(size_t)i * stride] = (uint16_t)((sum + win / 2) / win);
        int out = i - r;
        int in = i + r + 1;
        sum -= (out >= 0) ? tmp[out] : 0;
        sum += (in < n) ? tmp[in] : 0;
    }
}

// box_blur_line run down every column in [x0, x1) over rows [y0, y1) of a w wide plane, with the same
// sums and rounding, but a block of columns at a time across each row, so the plane is read row by row
// instead of a column at a time (a column walk misses the cache on every pixel of a picture in PSRAM).
inline void box_blur_columns(uint16_t *v, int w, int x0, int x1, int y0, int y1, int r)
{
    constexpr int BLOCK = 16;
    constexpr int MAX_R = 15;
    if ((r < 0) || (r > MAX_R) || (y1 <= y0)) {
        return;
    }
    const int n = y1 - y0;
    const int win = 2 * r + 1;
    uint16_t ring[(2 * MAX_R + 1) * BLOCK];  // the original values of the last win rows
    int sum[BLOCK];
    for (int bx = x0; bx < x1; bx += BLOCK) {
        const int cols = (x1 - bx < BLOCK) ? (x1 - bx) : BLOCK;
        for (int c = 0; c < cols; c++) {
            sum[c] = 0;
        }
        for (int i = 0; (i <= r) && (i < n); i++) {
            const uint16_t *row = v + (size_t)(y0 + i) * w + bx;
            for (int c = 0; c < cols; c++) {
                sum[c] += row[c];
            }
        }
        for (int i = 0; i < n; i++) {
            uint16_t *row = v + (size_t)(y0 + i) * w + bx;
            uint16_t *keep = ring + (size_t)(i % win) * BLOCK;
            const int out = i - r;
            const int in = i + r + 1;
            const uint16_t *gone = ring + (size_t)(((out % win) + win) % win) * BLOCK;
            const uint16_t *next = (in < n) ? v + (size_t)(y0 + in) * w + bx : nullptr;
            for (int c = 0; c < cols; c++) {
                keep[c] = row[c];
                row[c] = (uint16_t)((sum[c] + win / 2) / win);
                sum[c] -= (out >= 0) ? gone[c] : 0;
                sum[c] += (next != nullptr) ? next[c] : 0;
            }
        }
    }
}

// Draws white text centered in the canvas with its baseline at baseline_y, over a soft dark shadow.
// The canvas color plane is used as scratch for the shadow, so the canvas must be fresh. tmp needs
// max(w, h) values. Only the box the text and its shadow can reach is blurred and mixed; the rest is
// cleared, which gives the same pixels as working over the whole canvas.
inline void draw_text_with_shadow(Canvas &cv, const char *text, GlyphLookup lookup, void *ctx, int baseline_y,
                                  const TextShadow &sh, uint16_t *tmp)
{
    const int w = cv.w;
    const int h = cv.h;
    // Text coverage (0..255) into the alpha plane, full precision for now.
    memset(cv.alpha, 0, (size_t)w * h);
    memset(cv.color, 0, (size_t)w * h * sizeof(uint16_t));
    int tx0 = w;
    int tx1 = 0;
    int ty0 = h;
    int ty1 = 0;
    int pen_16 = ((w - text_width(text, lookup, ctx)) / 2) * 16;
    for (const char *p = text; *p != '\0'; p++) {
        GlyphBitmap gb;
        if (!lookup(ctx, *p, &gb)) {
            continue;
        }
        int gx = (pen_16 + 8) / 16 + gb.ofs_x;
        int gy = baseline_y - (gb.ofs_y + gb.box_h);
        for (int row = 0; row < gb.box_h; row++) {
            int y = gy + row;
            if ((y < 0) || (y >= h)) {
                continue;
            }
            for (int col = 0; col < gb.box_w; col++) {
                int x = gx + col;
                if ((x < 0) || (x >= w)) {
                    continue;
                }
                size_t i = (size_t)row * gb.box_w + col;
                int nib = (gb.bits[i / 2] >> ((i & 1) ? 0 : 4)) & 0x0F;
                if (nib == 0) {
                    continue;
                }
                uint8_t &dst = cv.alpha[(size_t)y * w + x];
                int v = dst + nib * 17;
                dst = (uint8_t)((v > 255) ? 255 : v);
                tx0 = (x < tx0) ? x : tx0;
                tx1 = (x + 1 > tx1) ? x + 1 : tx1;
                ty0 = (y < ty0) ? y : ty0;
                ty1 = (y + 1 > ty1) ? y + 1 : ty1;
            }
        }
        pen_16 += gb.adv_16;
    }
    if (tx0 >= tx1) {
        cv.finish_spans();
        return;
    }
    // The box: the text, its shadow moved down by offset_y, and two blurs of the blur radius each way.
    const int spread = 2 * sh.blur;
    int bx0 = tx0 - spread;
    int bx1 = tx1 + spread;
    int by0 = ((sh.offset_y < 0) ? ty0 + sh.offset_y : ty0) - spread;
    int by1 = ((sh.offset_y > 0) ? ty1 + sh.offset_y : ty1) + spread;
    bx0 = (bx0 < 0) ? 0 : bx0;
    by0 = (by0 < 0) ? 0 : by0;
    bx1 = (bx1 > w) ? w : bx1;
    by1 = (by1 > h) ? h : by1;
    // The shadow: the coverage moved down by offset_y, blurred, in the color plane.
    for (int y = by0; y < by1; y++) {
        int src = y - sh.offset_y;
        if ((src < 0) || (src >= h)) {
            continue;
        }
        uint16_t *dst = cv.color + (size_t)y * w;
        const uint8_t *from = cv.alpha + (size_t)src * w;
        for (int x = bx0; x < bx1; x++) {
            dst[x] = from[x];
        }
    }
    for (int pass = 0; pass < 2; pass++) {
        for (int y = by0; y < by1; y++) {
            box_blur_line(cv.color + (size_t)y * w + bx0, bx1 - bx0, 1, sh.blur, tmp);
        }
        box_blur_columns(cv.color, w, bx0, bx1, by0, by1, sh.blur);
    }
    // White text over the black shadow. Where there is no text the mix is the shadow alone, from a table.
    uint8_t shadow_only[256];
    for (int v = 0; v < 256; v++) {
        float s = sh.opacity * (v / 255.0f);
        int a8 = (int)(s * 255.0f + 0.5f);
        shadow_only[v] = (uint8_t)((a8 * cv.alpha_max + 127) / 255);
    }
    for (int y = by0; y < by1; y++) {
        uint16_t *crow = cv.color + (size_t)y * w;
        uint8_t *arow = cv.alpha + (size_t)y * w;
        for (int x = bx0; x < bx1; x++) {
            uint8_t cover = arow[x];
            uint16_t sv = crow[x];
            if (cover == 0) {
                crow[x] = 0;
                arow[x] = shadow_only[(sv > 255) ? 255 : sv];
                continue;
            }
            float t = cover / 255.0f;
            float s = sh.opacity * (sv / 255.0f);
            float a = t + s * (1.0f - t);
            int gray = (a > 0.0f) ? (int)(255.0f * t / a + 0.5f) : 0;
            cv.put(x, y, gray, (int)(a * 255.0f + 0.5f));
        }
    }
    cv.finish_spans();
}

} // namespace esp_brookesia::apps::timer
