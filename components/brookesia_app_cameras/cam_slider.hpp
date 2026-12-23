#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "cam_spinner.hpp"
#include "cam_view.hpp"

// The zoom slider on the right edge (Sandy, 2026-12-04, in place of pinch): a thin rounded track, filled from
// the bottom to a white round thumb, a pill beside the thumb with the zoom ("1.8x"), and a small tick at the
// starting filled view. The top is 3x filled, the bottom is fit (the whole picture with bars). Each step along
// the track multiplies the zoom by the same amount. It shows while a finger is on the screen and hides
// SLIDER_SHOW_MS after it lifts, the home bar's timing (main/home_bar_rule.hpp). A drag that starts in the
// right strip moves the zoom with the finger (the finger's height is the zoom); a drag elsewhere pans.
// The camera display task draws it into the rows it sends, like the name. Pure code, host tested.
namespace cameras {

constexpr uint32_t SLIDER_SHOW_MS = 3000;  // HOME_BAR_SHOW_MS

constexpr int SLIDER_X = 440;          // the track's centre
constexpr int TRACK_W = 8;
constexpr int TRACK_TOP = 90;          // the thumb's centre at 3x
constexpr int TRACK_BOTTOM = 390;      // the thumb's centre at fit
constexpr int THUMB_D = 28;
constexpr int PILL_W = 56;
constexpr int PILL_H = 28;
constexpr int PILL_GAP = 8;            // between the pill and the thumb
constexpr int PILL_X = SLIDER_X - THUMB_D / 2 - PILL_GAP - PILL_W;
constexpr int TICK_W = 6;              // a short mark each side of the track
constexpr int TICK_H = 2;

// The part of the screen the slider can touch (even, for the panel): the display task redraws it alone when
// the slider moves, shows or hides without a new picture.
constexpr int SL_X = 360;
constexpr int SL_Y = 72;
constexpr int SL_W = 100;
constexpr int SL_H = 336;

// Where a drag drives the slider: it starts in the last 70 px on the right, at the track's height.
constexpr int GRAB_X = 480 - 70;
constexpr int GRAB_TOP = TRACK_TOP - 40;
constexpr int GRAB_BOTTOM = TRACK_BOTTOM + 20;
constexpr int DRAG_SLOP = 8;           // px the finger moves before the zoom follows it

// The slider's position (0 at the bottom, fit; 1 at the top, 3x) for a finger at screen row y.
inline float slider_position_at(int y)
{
    float t = (float)(TRACK_BOTTOM - y) / (float)(TRACK_BOTTOM - TRACK_TOP);
    return std::clamp(t, 0.0f, 1.0f);
}

// The thumb's centre row for position t.
inline int slider_y_at(float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    return (int)std::lround(TRACK_BOTTOM - t * (TRACK_BOTTOM - TRACK_TOP));
}

// The position of a scale from fit (0) to max (1), even steps in ratio.
inline float zoom_position(const View &v, float scale)
{
    float lo = v.fit_scale();
    float hi = v.max_scale();
    if (hi <= lo * 1.0001f) {
        return 0;
    }
    return std::clamp(std::log(scale / lo) / std::log(hi / lo), 0.0f, 1.0f);
}

inline float zoom_position(const View &v)
{
    return zoom_position(v, v.scale());
}

// Sets the zoom for slider position t, about the centre of the view now (then clamped, so no black shows
// past the picture beyond the bars at fit). False when nothing changed.
inline bool set_zoom_position(View *v, float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    float lo = v->fit_scale();
    float hi = v->max_scale();
    float s = (t <= 0) ? lo : ((t >= 1) ? hi : lo * std::pow(hi / lo, t));
    return v->set_scale(s);
}

// The pill's text for the zoom now, relative to filled: "0.7x" at fit, "1.0x" filled, "3.0x" at the top.
inline void zoom_text(const View &v, char *out, size_t n)
{
    snprintf(out, n, "%.1fx", (double)v.zoom());
}

// Shown on any touch, hidden SLIDER_SHOW_MS after the finger lifts. Hidden when the app opens.
class SliderShow {
public:
    bool update(uint32_t now_ms, bool touch_down)
    {
        if (touch_down) {
            _touched = true;
            _last_ms = now_ms;
            return true;
        }
        return _touched && ((int32_t)(now_ms - _last_ms) < (int32_t)SLIDER_SHOW_MS);
    }

    void reset()
    {
        _touched = false;
        _last_ms = 0;
    }

private:
    bool _touched = false;
    uint32_t _last_ms = 0;
};

// The camera's name bottom left (Sandy, 2026-12-04): shown when the app opens and on every camera switch or
// reset (trigger), and on any touch with the slider; hidden NAME_SHOW_MS (the slider's 3 s) after the last
// trigger or the finger's lift. Hidden before the first trigger.
constexpr uint32_t NAME_SHOW_MS = SLIDER_SHOW_MS;

class NameShow {
public:
    void trigger(uint32_t now_ms)
    {
        _started = true;
        _last_ms = now_ms;
    }

    bool update(uint32_t now_ms, bool touch_down)
    {
        if (touch_down) {
            trigger(now_ms);
            return true;
        }
        return _started && ((int32_t)(now_ms - _last_ms) < (int32_t)NAME_SHOW_MS);
    }

    void reset()
    {
        _started = false;
        _last_ms = 0;
    }

private:
    bool _started = false;
    uint32_t _last_ms = 0;
};

// One finger: a press in the right strip drives the slider (once it moves DRAG_SLOP up or down, the zoom
// follows the finger's height); anywhere else it pans.
class ZoomDrag {
public:
    void press(int x, int y)
    {
        _grab = (x >= GRAB_X) && (y >= GRAB_TOP) && (y <= GRAB_BOTTOM);
        _active = false;
        _y0 = y;
    }

    // The finger at (x, y). True while the zoom follows it.
    bool move(int x, int y)
    {
        (void)x;
        if (_grab && !_active && (std::abs(y - _y0) >= DRAG_SLOP)) {
            _active = true;
        }
        return _active;
    }

    // True when this press belongs to the slider (it never pans).
    bool grabbing() const
    {
        return _grab;
    }

    bool active() const
    {
        return _active;
    }

    void release()
    {
        _grab = false;
        _active = false;
    }

private:
    bool _grab = false;
    bool _active = false;
    int _y0 = 0;
};

// Coverage (0..1) of a rounded rectangle (x0, y0)-(x1, y1) with corner radius r at pixel (px, py), anti aliased.
inline float rrect_cover(int px, int py, float x0, float y0, float x1, float y1, float r)
{
    float cx = px + 0.5f;
    float cy = py + 0.5f;
    float hx = (x1 - x0) / 2;
    float hy = (y1 - y0) / 2;
    float qx = std::fabs(cx - (x0 + hx)) - (hx - r);
    float qy = std::fabs(cy - (y0 + hy)) - (hy - r);
    float ox = std::max(qx, 0.0f);
    float oy = std::max(qy, 0.0f);
    float d = std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
    return std::clamp(0.5f - d, 0.0f, 1.0f);
}

inline void put_max(uint8_t *m, int i, float a)
{
    int v = (int)(a * 255 + 0.5f);
    if (v > m[i]) {
        m[i] = (uint8_t)std::min(v, 255);
    }
}

// Draws the slider into two SL_W x SL_H masks: light (white over the picture) and shade (the picture
// darkened), blended per pixel like the name (label_px: darkened by shade, then white by light). thumb_y is
// the thumb's centre row, tick_y the filled view's row, pill the pill text's coverage (PILL_W x PILL_H, or
// nullptr while it is not rendered yet).
inline void draw_slider(uint8_t *light, uint8_t *shade, int thumb_y, int tick_y, const uint8_t *pill)
{
    memset(light, 0, (size_t)SL_W * SL_H);
    memset(shade, 0, (size_t)SL_W * SL_H);
    auto box = [&](int x0, int y0, int x1, int y1, auto fn) {
        x0 = std::max(x0, SL_X);
        y0 = std::max(y0, SL_Y);
        x1 = std::min(x1, SL_X + SL_W);
        y1 = std::min(y1, SL_Y + SL_H);
        for (int y = y0; y < y1; y++) {
            for (int x = x0; x < x1; x++) {
                fn(x, y, (y - SL_Y) * SL_W + (x - SL_X));
            }
        }
    };
    // The track: a translucent grey rail above the thumb, white below it (the filled part).
    float tx0 = SLIDER_X - TRACK_W / 2.0f;
    float tx1 = SLIDER_X + TRACK_W / 2.0f;
    float ty0 = TRACK_TOP - TRACK_W / 2.0f;
    float ty1 = TRACK_BOTTOM + TRACK_W / 2.0f;
    box((int)tx0 - 2, (int)ty0 - 2, (int)tx1 + 2, (int)ty1 + 2, [&](int x, int y, int i) {
        float c = rrect_cover(x, y, tx0, ty0, tx1, ty1, TRACK_W / 2.0f);
        if (c <= 0) {
            return;
        }
        if (y >= thumb_y) {
            put_max(light, i, 0.92f * c);
            put_max(shade, i, 0.30f * c);
        } else {
            put_max(light, i, 0.28f * c);
            put_max(shade, i, 0.45f * c);
        }
    });
    // The tick at the filled view: a short white mark each side of the track, on a dark edge.
    for (int side = 0; side < 2; side++) {
        int x0 = side ? (int)tx1 + 2 : (int)tx0 - 2 - TICK_W;
        box(x0 - 1, tick_y - TICK_H / 2 - 1, x0 + TICK_W + 1, tick_y + TICK_H / 2 + 1, [&](int x, int y, int i) {
            float c = rrect_cover(x, y, (float)x0, (float)(tick_y - TICK_H / 2), (float)(x0 + TICK_W),
                                  (float)(tick_y + TICK_H / 2), 1.0f);
            put_max(light, i, 0.85f * c);
            put_max(shade, i, 0.35f);
        });
    }
    // The thumb: a white disc on a soft shadow.
    float r = THUMB_D / 2.0f;
    box(SLIDER_X - (int)r - 4, thumb_y - (int)r - 3, SLIDER_X + (int)r + 4, thumb_y + (int)r + 5, [&](int x, int y, int i) {
        float dx = x + 0.5f - SLIDER_X;
        float dy = y + 0.5f - thumb_y;
        float d = std::sqrt(dx * dx + dy * dy);
        float disc = std::clamp(r + 0.5f - d, 0.0f, 1.0f);
        float dsy = y + 0.5f - (thumb_y + 1.0f);
        float sd = std::sqrt(dx * dx + dsy * dsy);
        float soft = std::clamp((r + 3.0f - sd) / 4.0f, 0.0f, 1.0f);
        put_max(shade, i, 0.45f * soft);
        if (disc > 0) {
            light[i] = 0;  // the disc covers the track under it
            put_max(light, i, disc);
        }
    });
    // The pill: dark and rounded, the zoom in white, centred on the thumb's row.
    int py0 = std::clamp(thumb_y - PILL_H / 2, SL_Y, SL_Y + SL_H - PILL_H);
    box(PILL_X, py0, PILL_X + PILL_W, py0 + PILL_H, [&](int x, int y, int i) {
        float c = rrect_cover(x, y, (float)PILL_X, (float)py0, (float)(PILL_X + PILL_W), (float)(py0 + PILL_H),
                              PILL_H / 2.0f);
        put_max(shade, i, 0.55f * c);
        if (pill != nullptr) {
            int t = pill[(y - py0) * PILL_W + (x - PILL_X)];
            put_max(light, i, c * t / 255.0f);
        }
    });
}

// Blends the slider into one row of pixels (panel order) that starts at screen x0, w wide, at screen row y.
// Nothing when light is nullptr (the slider is hidden).
inline void slider_row(uint16_t *row, int x0, int w, int y, const uint8_t *light, const uint8_t *shade)
{
    if ((light == nullptr) || (y < SL_Y) || (y >= SL_Y + SL_H)) {
        return;
    }
    int from = std::max(x0, SL_X);
    int to = std::min(x0 + w, SL_X + SL_W);
    const uint8_t *l = light + (y - SL_Y) * SL_W;
    const uint8_t *sh = shade + (y - SL_Y) * SL_W;
    for (int x = from; x < to; x++) {
        int i = x - SL_X;
        row[x - x0] = label_px(row[x - x0], l[i], sh[i]);
    }
}

// The picture under the slider's box (panel order, SL_W x SL_H) from the frame now: pixels of the picture
// px (pw x ph at screen x, y), black where the picture does not reach.
inline void copy_under_rect(uint16_t *out, int bx, int by, int bw, int bh, const uint16_t *px, int x, int y, int pw,
                            int ph)
{
    for (int r = 0; r < bh; r++) {
        int sy = by + r;
        uint16_t *dst = out + (size_t)r * bw;
        if ((px == nullptr) || (sy < y) || (sy >= y + ph)) {
            memset(dst, 0, (size_t)bw * 2);
            continue;
        }
        for (int c = 0; c < bw; c++) {
            int sx = bx + c;
            dst[c] = ((sx >= x) && (sx < x + pw)) ? px[(size_t)(sy - y) * pw + (sx - x)] : 0;
        }
    }
}

inline void copy_under_slider(uint16_t *out, const uint16_t *px, int x, int y, int pw, int ph)
{
    copy_under_rect(out, SL_X, SL_Y, SL_W, SL_H, px, x, y, pw, ph);
}

} // namespace cameras
