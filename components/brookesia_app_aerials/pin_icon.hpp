#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

// The pin icon of Aerials and the Timer, drawn without LVGL in the look of the Timer's controls: a 3 px white
// stroke (60% opaque, shadow too) with round ends over a soft dark shadow 2 px down, no background. An upright push pin, outlined when
// the video playing is not the pinned one, filled when it is. The picture is PIN_PIC x PIN_PIC with the icon
// in the middle; the rest is room for the shadow.

namespace esp_brookesia::apps::aerials {

constexpr int PIN_PIC = 56;
constexpr float PIN_STROKE = 3.0f;      // the Timer's BTN_STROKE
constexpr float PIN_SCALE = 1.4f;       // the shape is drawn on a 24 px grid, about 29 px tall on the screen
constexpr float PIN_SHADOW_REACH = 6.0f;
constexpr float PIN_SHADOW_DROP = 2.0f;
constexpr float PIN_SHADOW_ALPHA = 0.45f;
constexpr float PIN_OPACITY = 153.0f / 255.0f;  // 60%: the line and its shadow both

struct PinPoint {
    float x;
    float y;
};

// The pin on its 24 px grid (y down): the head, a wider top cap, the body and its wide collar as one closed
// outline, then the needle under it.
constexpr PinPoint PIN_OUTLINE[] = {
    {6.5f, 2.5f}, {17.5f, 2.5f}, {15.5f, 5.0f}, {15.5f, 9.0f}, {19.0f, 13.0f},
    {5.0f, 13.0f}, {8.5f, 9.0f}, {8.5f, 5.0f},
};
constexpr int PIN_OUTLINE_N = sizeof(PIN_OUTLINE) / sizeof(PIN_OUTLINE[0]);
constexpr PinPoint PIN_NEEDLE[2] = {{12.0f, 13.0f}, {12.0f, 21.0f}};
constexpr PinPoint PIN_GRID_CENTER = {12.0f, 11.75f};

inline float pin_clamp01(float v)
{
    return (v < 0.0f) ? 0.0f : ((v > 1.0f) ? 1.0f : v);
}

inline float pin_seg_dist(float px, float py, float x0, float y0, float x1, float y1)
{
    float dx = x1 - x0;
    float dy = y1 - y0;
    float len2 = dx * dx + dy * dy;
    float t = (len2 > 0.0f) ? ((px - x0) * dx + (py - y0) * dy) / len2 : 0.0f;
    t = pin_clamp01(t);
    return hypotf(px - (x0 + t * dx), py - (y0 + t * dy));
}

// The pin's points in picture pixels. The center sits on a pixel's middle, so the needle is exactly 3 px.
inline PinPoint pin_px(const PinPoint &p)
{
    return {PIN_PIC / 2.0f + 0.5f + (p.x - PIN_GRID_CENTER.x) * PIN_SCALE,
            PIN_PIC / 2.0f + 0.5f + (p.y - PIN_GRID_CENTER.y) * PIN_SCALE};
}

// Distance from (px, py) to the nearest stroke's center line, in picture pixels; inside: within the outline.
inline float pin_dist(float px, float py, bool *inside)
{
    float d = 1e9f;
    bool in = false;
    for (int i = 0; i < PIN_OUTLINE_N; i++) {
        PinPoint a = pin_px(PIN_OUTLINE[i]);
        PinPoint b = pin_px(PIN_OUTLINE[(i + 1) % PIN_OUTLINE_N]);
        d = fminf(d, pin_seg_dist(px, py, a.x, a.y, b.x, b.y));
        if (((a.y > py) != (b.y > py)) && (px < a.x + (py - a.y) * (b.x - a.x) / (b.y - a.y))) {
            in = !in;
        }
    }
    PinPoint n0 = pin_px(PIN_NEEDLE[0]);
    PinPoint n1 = pin_px(PIN_NEEDLE[1]);
    d = fminf(d, pin_seg_dist(px, py, n0.x, n0.y, n1.x, n1.y));
    *inside = in;
    return d;
}

// How much of a pixel the white shape covers (0..1). Filled: the inside too.
inline float pin_cover(float px, float py, bool filled)
{
    bool inside = false;
    float d = pin_dist(px, py, &inside);
    if (filled && inside) {
        return 1.0f;
    }
    return pin_clamp01(PIN_STROKE / 2.0f + 0.5f - d);
}

// Draws the pin: put(col, row, gray, alpha) with gray and alpha 0..255 (straight alpha) for every pixel of
// the PIN_PIC square that has any alpha. Pixels it does not put stay transparent.
template <class Put>
void draw_pin_icon(bool filled, Put put)
{
    const float hw = PIN_STROKE / 2.0f;
    for (int row = 0; row < PIN_PIC; row++) {
        float py = row + 0.5f;
        for (int col = 0; col < PIN_PIC; col++) {
            float px = col + 0.5f;
            float line = pin_cover(px, py, filled);
            bool inside_s = false;
            float ds = pin_dist(px, py - PIN_SHADOW_DROP, &inside_s);
            if (filled && inside_s) {
                ds = 0.0f;
            }
            float k = pin_clamp01(1.0f - (ds - hw) / PIN_SHADOW_REACH);
            float shadow = PIN_SHADOW_ALPHA * k * k;
            // The shadow (black), then the line over it.
            float a = line + shadow * (1.0f - line);
            if (a <= 0.0f) {
                continue;
            }
            float gray = 255.0f * line / a;
            put(col, row, (int)(gray + 0.5f), (int)(a * PIN_OPACITY * 255.0f + 0.5f));
        }
    }
}

// Draws the pin into the player's overlay format: native RGB565 color, alpha 0..alpha_max and the per row
// spans (2 per row: first and one past the last column with alpha), PIN_PIC x PIN_PIC.
inline void draw_pin_overlay(bool filled, uint16_t *color, uint8_t *alpha, uint16_t *span, int alpha_max)
{
    memset(color, 0, sizeof(uint16_t) * PIN_PIC * PIN_PIC);
    memset(alpha, 0, PIN_PIC * PIN_PIC);
    draw_pin_icon(filled, [&](int col, int row, int gray, int a) {
        size_t i = (size_t)row * PIN_PIC + col;
        int g = (gray < 0) ? 0 : ((gray > 255) ? 255 : gray);
        color[i] = (uint16_t)(((g >> 3) << 11) | ((g >> 2) << 5) | (g >> 3));
        alpha[i] = (uint8_t)((a * alpha_max + 127) / 255);
    });
    if (span == nullptr) {
        return;
    }
    for (int row = 0; row < PIN_PIC; row++) {
        const uint8_t *a = alpha + (size_t)row * PIN_PIC;
        int first = PIN_PIC;
        int end = 0;
        for (int col = 0; col < PIN_PIC; col++) {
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

} // namespace esp_brookesia::apps::aerials
