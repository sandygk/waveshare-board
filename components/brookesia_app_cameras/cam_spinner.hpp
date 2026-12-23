#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// The loading indicator (Sandy, 2026-12-03): while no picture of the camera shows yet, a small white arc
// turns, eased, in the middle of the screen over black or the last picture dimmed to about 60%, with one
// short line under it. Drawn by the camera display task into one small box (partial redraw), so it costs a
// few ms a tick. Pure code, host tested.
namespace cameras {

// The box around the spinner and its line, centered on the screen.
constexpr int SPIN_BOX_W = 240;
constexpr int SPIN_BOX_H = 104;
constexpr int SPIN_BOX_X = (480 - SPIN_BOX_W) / 2;
constexpr int SPIN_BOX_Y = (480 - SPIN_BOX_H) / 2;
constexpr int SPIN_D = 44;          // arc diameter
constexpr int SPIN_THICK = 5;       // arc thickness
constexpr int SPIN_CX = SPIN_BOX_W / 2;
constexpr int SPIN_CY = SPIN_D / 2 + 4;
constexpr int SPIN_TEXT_Y = SPIN_D + 18;  // the line's top, inside the box
constexpr int SPIN_TEXT_H = 26;
constexpr int SPIN_SWEEP_DEG = 100;
constexpr uint32_t SPIN_PERIOD_MS = 1100;  // one turn
constexpr uint32_t SPIN_TICK_MS = 33;
constexpr int DIM_256 = 154;  // 60 % brightness

// Ease in and out (smoothstep) on 0..1.
inline float ease_in_out(float t)
{
    t = (t < 0) ? 0 : ((t > 1) ? 1 : t);
    return t * t * (3 - 2 * t);
}

// The arc's start angle in degrees (0 at 12 o'clock, clockwise) at time ms: each turn speeds up and slows
// down, and the arc leads by its sweep.
inline float spinner_angle(uint32_t ms)
{
    float phase = (float)(ms % SPIN_PERIOD_MS) / (float)SPIN_PERIOD_MS;
    return 360.0f * ease_in_out(phase);
}

// The arc's coverage (0..255) at pixel (x, y) of a box whose arc centre is (cx, cy), with outer radius r,
// thickness w, from start degrees over sweep degrees. The edges along the ring are anti aliased; the ends
// are round.
inline int arc_alpha(int x, int y, float cx, float cy, float r, float w, float start, float sweep)
{
    float dx = (x + 0.5f) - cx;
    float dy = (y + 0.5f) - cy;
    float d = std::sqrt(dx * dx + dy * dy);
    float mid = r - w / 2;
    float half = w / 2;
    // Angle from 12 o'clock, clockwise, 0..360.
    float a = std::atan2(dx, -dy) * 57.29578f;
    if (a < 0) {
        a += 360;
    }
    float rel = a - start;
    while (rel < 0) {
        rel += 360;
    }
    while (rel >= 360) {
        rel -= 360;
    }
    float cover = 0;
    if (rel <= sweep) {
        float edge = half - std::fabs(d - mid);  // > 0 inside the ring
        cover = edge + 0.5f;
    } else {
        // Round caps at both ends.
        for (int end = 0; end < 2; end++) {
            float ang = (start + (end ? sweep : 0)) / 57.29578f;
            float ex = cx + mid * std::sin(ang);
            float ey = cy - mid * std::cos(ang);
            float ed = std::sqrt(((x + 0.5f) - ex) * ((x + 0.5f) - ex) + ((y + 0.5f) - ey) * ((y + 0.5f) - ey));
            float c = half - ed + 0.5f;
            cover = (c > cover) ? c : cover;
        }
    }
    cover = (cover < 0) ? 0 : ((cover > 1) ? 1 : cover);
    return (int)(cover * 255 + 0.5f);
}

inline uint16_t swap16(uint16_t c)
{
    return (uint16_t)((c >> 8) | (c << 8));
}

// A panel order (big endian) RGB565 pixel at k/256 of its brightness.
inline uint16_t dim565be(uint16_t be, int k)
{
    uint16_t c = swap16(be);
    int r = ((c >> 11) & 31) * k >> 8;
    int g = ((c >> 5) & 63) * k >> 8;
    int b = (c & 31) * k >> 8;
    return swap16((uint16_t)((r << 11) | (g << 5) | b));
}

// White over a panel order pixel at alpha a (0..255).
inline uint16_t blend_white565be(uint16_t be, int a)
{
    if (a <= 0) {
        return be;
    }
    if (a >= 255) {
        return 0xFFFF;
    }
    uint16_t c = swap16(be);
    int r = (c >> 11) & 31;
    int g = (c >> 5) & 63;
    int b = c & 31;
    r = r + (((31 - r) * a + 127) / 255);
    g = g + (((63 - g) * a + 127) / 255);
    b = b + (((31 - b) * a + 127) / 255);
    return swap16((uint16_t)((r << 11) | (g << 5) | b));
}

// Draws one tick of the box into out (SPIN_BOX_W x SPIN_BOX_H, panel order): the background bg (the dimmed
// last picture, or black when bg is nullptr), the arc at time ms, and the line's coverage text_alpha
// (SPIN_BOX_W x SPIN_TEXT_H, 0..255 each, or nullptr) at SPIN_TEXT_Y.
inline void draw_spinner_box(uint16_t *out, const uint16_t *bg, const uint8_t *text_alpha, uint32_t ms)
{
    float start = spinner_angle(ms);
    float r = SPIN_D / 2.0f;
    for (int y = 0; y < SPIN_BOX_H; y++) {
        for (int x = 0; x < SPIN_BOX_W; x++) {
            uint16_t px = (bg != nullptr) ? bg[y * SPIN_BOX_W + x] : 0;
            int a = 0;
            if ((y < SPIN_CY + SPIN_D / 2 + 2) && (x >= SPIN_CX - SPIN_D / 2 - 2) && (x < SPIN_CX + SPIN_D / 2 + 2)) {
                a = arc_alpha(x, y, (float)SPIN_CX, (float)SPIN_CY, r, (float)SPIN_THICK, start, (float)SPIN_SWEEP_DEG);
            }
            if ((text_alpha != nullptr) && (y >= SPIN_TEXT_Y) && (y < SPIN_TEXT_Y + SPIN_TEXT_H)) {
                int t = text_alpha[(y - SPIN_TEXT_Y) * SPIN_BOX_W + x];
                a = (t > a) ? t : a;
            }
            out[y * SPIN_BOX_W + x] = blend_white565be(px, a);
        }
    }
}

// The camera's name, bottom left (Sandy, 2026-12-03): plain white text with a soft dark shadow (offset 0 1 px,
// about 3 px blur, black at 80 %). LVGL renders the text once per name as coverage; the shadow is made from it
// here; the display task blends both over every picture row it sends that crosses the box.
constexpr int LABEL_W = 320;
constexpr int LABEL_H = 48;
constexpr int LABEL_X = 34;                // inside the rounded corner at this height (board.md table)
constexpr int LABEL_Y = 480 - 34 - LABEL_H;
constexpr int SHADOW_DY = 1;
constexpr int SHADOW_BLUR = 3;
constexpr int SHADOW_256 = 204;            // 80 %

// lv_snapshot draws an object together with its ext draw size on every side, and refuses (LV_RESULT_INVALID,
// nothing drawn) a buffer smaller than that. LVGL gives every label an ext draw size of a quarter of its font's
// line height (8 px for Montserrat 30, 5 px for Montserrat 20), so a buffer of the label's own size is always
// refused. SnapshotShape is the buffer to hand it: the object's size plus ext on every side, RGB565.
struct SnapshotShape {
    int w;
    int h;
    int stride;    // bytes a row
    size_t bytes;
};

inline SnapshotShape snapshot_shape(int w, int h, int ext)
{
    SnapshotShape s;
    s.w = w + 2 * ext;
    s.h = h + 2 * ext;
    s.stride = s.w * 2;
    s.bytes = (size_t)s.stride * s.h;
    return s;
}

// The w x h coverage (0..255) of white text on black from an RGB565 snapshot (stride bytes a row, native
// order) that has ext px around the object: the green channel, which carries the most bits of the grey.
inline void coverage_from_snapshot(const uint8_t *data, int stride, int ext, int w, int h, uint8_t *out)
{
    for (int y = 0; y < h; y++) {
        const uint8_t *row = data + (size_t)(y + ext) * stride + (size_t)ext * 2;
        for (int x = 0; x < w; x++) {
            uint16_t px;
            memcpy(&px, row + x * 2, 2);
            out[y * w + x] = (uint8_t)(((px >> 5) & 63) * 255 / 63);
        }
    }
}

// shadow = text moved down dy, blurred (two box passes of radius r each way), at k/256.
inline void make_shadow(const uint8_t *text, uint8_t *shadow, int w, int h, int dy, int r, int k)
{
    // Heap, not static: on the board blocks this size come from PSRAM, static ones would take internal RAM.
    std::vector<int> tmp_v((size_t)w * h);
    std::vector<int> pass_v((size_t)w * h);
    int *tmp = tmp_v.data();
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int sy = y - dy;
            tmp[y * w + x] = ((sy >= 0) && (sy < h)) ? text[sy * w + x] : 0;
        }
    }
    int *pass = pass_v.data();
    int half = (r + 1) / 2;
    for (int round = 0; round < 2; round++) {
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                int sum = 0;
                int n = 0;
                for (int k2 = -half; k2 <= half; k2++) {
                    int xx = x + k2;
                    if ((xx >= 0) && (xx < w)) {
                        sum += tmp[y * w + xx];
                    }
                    n++;
                }
                pass[y * w + x] = sum / n;
            }
        }
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                int sum = 0;
                int n = 0;
                for (int k2 = -half; k2 <= half; k2++) {
                    int yy = y + k2;
                    if ((yy >= 0) && (yy < h)) {
                        sum += pass[yy * w + x];
                    }
                    n++;
                }
                tmp[y * w + x] = sum / n;
            }
        }
    }
    for (int i = 0; i < w * h; i++) {
        int v = tmp[i] * k >> 8;
        shadow[i] = (uint8_t)((v > 255) ? 255 : v);
    }
}

// One panel order pixel under the label: darkened by the shadow, then the white text over it.
inline uint16_t label_px(uint16_t be, int text, int shadow)
{
    if ((text == 0) && (shadow == 0)) {
        return be;
    }
    uint16_t c = (shadow > 0) ? dim565be(be, 256 - shadow) : be;
    return blend_white565be(c, text);
}

// Blends the label into one row of pixels (panel order) that starts at screen x0, w wide, at screen row y.
inline void label_row(uint16_t *row, int x0, int w, int y, const uint8_t *text, const uint8_t *shadow)
{
    if ((text == nullptr) || (y < LABEL_Y) || (y >= LABEL_Y + LABEL_H)) {
        return;
    }
    int from = std::max(x0, LABEL_X);
    int to = std::min(x0 + w, LABEL_X + LABEL_W);
    const uint8_t *t = text + (y - LABEL_Y) * LABEL_W;
    const uint8_t *sh = shadow + (y - LABEL_Y) * LABEL_W;
    for (int x = from; x < to; x++) {
        int i = x - LABEL_X;
        row[x - x0] = label_px(row[x - x0], t[i], sh[i]);
    }
}

} // namespace cameras
