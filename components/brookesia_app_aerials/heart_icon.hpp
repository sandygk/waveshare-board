#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include "pin_icon.hpp"

// The heart of the video favorites (Aerials and the Timer), drawn without LVGL in the pin's look
// (pin_icon.hpp): the same 3 px white stroke with round ends and joins, the same 60% opacity, the same soft
// dark shadow 2 px down, outlined when the video playing is not a favorite and filled when it is. It keeps its
// own proportions and is scaled evenly so its outline is as tall as the pin's (the same ink height on the
// screen), centered on the same spot. The shape is
// the heart of Sandy's mockup on the pin's 24 px grid: M12 20 s-7-4.6-7-10 a4 4 0 0 1 7-2.5 A4 4 0 0 1 19 10
// c0 5.4-7 10-7 10z. The same shape, smaller and filled, is the dark heart in the mode's pill.

namespace esp_brookesia::apps::aerials {

constexpr int HEART_SEG = 10;                // points per curve or arc
constexpr int HEART_N = 4 * HEART_SEG;       // points of the closed outline

struct HeartOutline {
    PinPoint p[HEART_N];
};

inline PinPoint heart_cubic(PinPoint a, PinPoint b, PinPoint c, PinPoint d, float t)
{
    float u = 1.0f - t;
    float k0 = u * u * u;
    float k1 = 3.0f * u * u * t;
    float k2 = 3.0f * u * t * t;
    float k3 = t * t * t;
    return {k0 * a.x + k1 * b.x + k2 * c.x + k3 * d.x, k0 * a.y + k1 * b.y + k2 * c.y + k3 * d.y};
}

// The outline on the 24 px grid (y down), from the bottom tip round the left lobe, the right lobe and back.
inline HeartOutline make_heart_outline()
{
    HeartOutline h;
    int n = 0;
    // s-7-4.6-7-10 from (12, 20): the first control point is the start itself.
    for (int i = 0; i < HEART_SEG; i++) {
        h.p[n++] = heart_cubic({12, 20}, {12, 20}, {5, 15.4f}, {5, 10}, (float)i / HEART_SEG);
    }
    // The two arcs of radius 4: centers below their chords, swept clockwise on the screen over the top.
    const float r = 4.0f;
    const PinPoint centers[2] = {{9.0f, 10.14f}, {15.0f, 10.14f}};
    const PinPoint from[2] = {{5, 10}, {12, 7.5f}};
    const PinPoint to[2] = {{12, 7.5f}, {19, 10}};
    for (int a = 0; a < 2; a++) {
        float t0 = atan2f(from[a].y - centers[a].y, from[a].x - centers[a].x);
        float t1 = atan2f(to[a].y - centers[a].y, to[a].x - centers[a].x);
        while (t1 < t0) {
            t1 += 2.0f * (float)M_PI;
        }
        for (int i = 0; i < HEART_SEG; i++) {
            float t = t0 + (t1 - t0) * (float)i / HEART_SEG;
            h.p[n++] = {centers[a].x + r * cosf(t), centers[a].y + r * sinf(t)};
        }
    }
    // c0 5.4-7 10-7 10 from (19, 10) back to the tip.
    for (int i = 0; i < HEART_SEG; i++) {
        h.p[n++] = heart_cubic({19, 10}, {19, 15.4f}, {12, 20}, {12, 20}, (float)i / HEART_SEG);
    }
    return h;
}

inline const HeartOutline &heart_outline()
{
    static const HeartOutline h = make_heart_outline();
    return h;
}

// The heart's outline in picture pixels: a pic x pic picture with the heart in the middle at `scale`, ready
// to measure against.
struct HeartPx {
    PinPoint p[HEART_N];
    float x0, y0, x1, y1;  // the outline's box
};

// A box on the 24 px grid.
struct GridBox {
    float x0, y0, x1, y1;
};

// The heart outline's box on the grid (about x 5 to 19, y 6.1 to 20).
inline GridBox heart_grid_box()
{
    const HeartOutline &h = heart_outline();
    GridBox b = {1e9f, 1e9f, -1e9f, -1e9f};
    for (int i = 0; i < HEART_N; i++) {
        b.x0 = fminf(b.x0, h.p[i].x);
        b.y0 = fminf(b.y0, h.p[i].y);
        b.x1 = fmaxf(b.x1, h.p[i].x);
        b.y1 = fmaxf(b.y1, h.p[i].y);
    }
    return b;
}

// The pin's outline box on the grid (its head, body and needle: x 5 to 19, y 2.5 to 21).
inline GridBox pin_grid_box()
{
    GridBox b = {1e9f, 1e9f, -1e9f, -1e9f};
    for (int i = 0; i < PIN_OUTLINE_N; i++) {
        b.x0 = fminf(b.x0, PIN_OUTLINE[i].x);
        b.y0 = fminf(b.y0, PIN_OUTLINE[i].y);
        b.x1 = fmaxf(b.x1, PIN_OUTLINE[i].x);
        b.y1 = fmaxf(b.y1, PIN_OUTLINE[i].y);
    }
    for (const PinPoint &n : PIN_NEEDLE) {
        b.x0 = fminf(b.x0, n.x);
        b.y0 = fminf(b.y0, n.y);
        b.x1 = fmaxf(b.x1, n.x);
        b.y1 = fmaxf(b.y1, n.y);
    }
    return b;
}

// The grid's point (gx, gy) lands on (ox + gx * sx, oy + gy * sy).
inline HeartPx heart_px_at(float ox, float oy, float sx, float sy)
{
    const HeartOutline &h = heart_outline();
    HeartPx out;
    out.x0 = out.y0 = 1e9f;
    out.x1 = out.y1 = -1e9f;
    for (int i = 0; i < HEART_N; i++) {
        PinPoint q = {ox + h.p[i].x * sx, oy + h.p[i].y * sy};
        out.p[i] = q;
        out.x0 = fminf(out.x0, q.x);
        out.y0 = fminf(out.y0, q.y);
        out.x1 = fmaxf(out.x1, q.x);
        out.y1 = fmaxf(out.y1, q.y);
    }
    return out;
}

// The heart in the middle of a pic x pic picture (its box's middle on a pixel's middle, as the pin's), scaled by
// sx and sy.
inline HeartPx heart_px(int pic, float sx, float sy)
{
    GridBox b = heart_grid_box();
    float cx = (b.x0 + b.x1) / 2.0f;
    float cy = (b.y0 + b.y1) / 2.0f;
    return heart_px_at(pic / 2.0f + 0.5f - cx * sx, pic / 2.0f + 0.5f - cy * sy, sx, sy);
}

// The heart's scale in the pin's picture: one scale both ways, so its outline is as tall as the pin's.
struct HeartScale {
    float sx;
    float sy;
};

inline HeartScale heart_pin_scale()
{
    GridBox h = heart_grid_box();
    GridBox p = pin_grid_box();
    float k = PIN_SCALE * (p.y1 - p.y0) / (h.y1 - h.y0);
    return {k, k};
}

// Distance from (px, py) to the outline, in pixels; inside: within it.
inline float heart_dist(const HeartPx &h, float px, float py, bool *inside)
{
    float d2 = 1e18f;
    bool in = false;
    for (int i = 0; i < HEART_N; i++) {
        const PinPoint &a = h.p[i];
        const PinPoint &b = h.p[(i + 1) % HEART_N];
        float dx = b.x - a.x;
        float dy = b.y - a.y;
        float len2 = dx * dx + dy * dy;
        float t = (len2 > 0.0f) ? ((px - a.x) * dx + (py - a.y) * dy) / len2 : 0.0f;
        t = pin_clamp01(t);
        float ex = px - (a.x + t * dx);
        float ey = py - (a.y + t * dy);
        d2 = fminf(d2, ex * ex + ey * ey);
        if (((a.y > py) != (b.y > py)) && (px < a.x + (py - a.y) * (b.x - a.x) / (b.y - a.y))) {
            in = !in;
        }
    }
    *inside = in;
    return sqrtf(d2);
}

// How much of a pixel a filled heart (no stroke) covers, 0..1: for the pill's small dark heart.
inline float heart_fill_cover(const HeartPx &h, float px, float py)
{
    bool inside = false;
    float d = heart_dist(h, px, py, &inside);
    return pin_clamp01(inside ? 0.5f + d : 0.5f - d);
}

// Draws the heart in the pin's look: put(col, row, gray, alpha) with gray and alpha 0..255 (straight alpha)
// for every pixel of the pic x pic square that has any alpha. opacity scales the line and its shadow (the
// pin's PIN_OPACITY for the pin's look; 1 when the app fades the picture to 60% itself).
template <class Put>
void draw_heart_icon(bool filled, int pic, float sx, float sy, float opacity, Put put)
{
    const HeartPx h = heart_px(pic, sx, sy);
    const float hw = PIN_STROKE / 2.0f;
    const float reach = hw + PIN_SHADOW_REACH + 1.0f;
    for (int row = 0; row < pic; row++) {
        float py = row + 0.5f;
        if ((py < h.y0 - reach) || (py > h.y1 + reach + PIN_SHADOW_DROP)) {
            continue;
        }
        for (int col = 0; col < pic; col++) {
            float px = col + 0.5f;
            if ((px < h.x0 - reach) || (px > h.x1 + reach)) {
                continue;
            }
            bool inside = false;
            float d = heart_dist(h, px, py, &inside);
            float line = (filled && inside) ? 1.0f : pin_clamp01(hw + 0.5f - d);
            bool inside_s = false;
            float ds = heart_dist(h, px, py - PIN_SHADOW_DROP, &inside_s);
            if (filled && inside_s) {
                ds = 0.0f;
            }
            float k = pin_clamp01(1.0f - (ds - hw) / PIN_SHADOW_REACH);
            float shadow = PIN_SHADOW_ALPHA * k * k;
            float a = line + shadow * (1.0f - line);
            if (a <= 0.0f) {
                continue;
            }
            float gray = 255.0f * line / a;
            put(col, row, (int)(gray + 0.5f), (int)(a * opacity * 255.0f + 0.5f));
        }
    }
}

// Draws a heart into the player's overlay format (native RGB565, alpha 0..alpha_max, the per row spans),
// pic x pic, like draw_pin_overlay.
inline void draw_heart_overlay(bool filled, int pic, float sx, float sy, float opacity, uint16_t *color,
                               uint8_t *alpha, uint16_t *span, int alpha_max)
{
    memset(color, 0, sizeof(uint16_t) * pic * pic);
    memset(alpha, 0, (size_t)pic * pic);
    draw_heart_icon(filled, pic, sx, sy, opacity, [&](int col, int row, int gray, int a) {
        size_t i = (size_t)row * pic + col;
        int g = (gray < 0) ? 0 : ((gray > 255) ? 255 : gray);
        color[i] = (uint16_t)(((g >> 3) << 11) | ((g >> 2) << 5) | (g >> 3));
        alpha[i] = (uint8_t)((a * alpha_max + 127) / 255);
    });
    if (span == nullptr) {
        return;
    }
    for (int row = 0; row < pic; row++) {
        const uint8_t *a = alpha + (size_t)row * pic;
        int first = pic;
        int end = 0;
        for (int col = 0; col < pic; col++) {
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

// The favorites heart as the apps show it: the pin's size and 60% (no fade of its own; a tap only redraws
// it filled or outlined, as a tap on the pin does), pin_icon.hpp's draw_pin_icon for the heart.
template <class Put>
void draw_fav_heart(bool filled, Put put)
{
    HeartScale k = heart_pin_scale();
    draw_heart_icon(filled, PIN_PIC, k.sx, k.sy, PIN_OPACITY, put);
}

inline void draw_fav_heart_overlay(bool filled, uint16_t *color, uint8_t *alpha, uint16_t *span, int alpha_max)
{
    HeartScale k = heart_pin_scale();
    draw_heart_overlay(filled, PIN_PIC, k.sx, k.sy, PIN_OPACITY, color, alpha, span, alpha_max);
}

} // namespace esp_brookesia::apps::aerials
