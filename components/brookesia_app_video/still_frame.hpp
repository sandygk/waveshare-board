#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

// One full screen picture sent to the panel at once through the player's display path (player_show_still in
// video_player.hpp), for an app that shows still pictures with LVGL (Album Clock). Host tested
// (test/host/test_photos.cpp).
namespace esp_brookesia::apps::video {

// The order of a still: take the panel from LVGL (its flushes stop), blit the picture top to bottom through
// the display strip, rows lines at a time, with nothing else in between, then give the panel back with LVGL's
// dirty areas held, so the full redraw that hand back asks for is dropped: LVGL's screen already shows what
// went out, and redrawing it would send the same picture again in LVGL's strips. False when the panel could
// not be taken (nothing was sent) or a blit failed (the caller has LVGL redraw the screen).
template <typename Ops>
bool send_still(Ops &ops, int height, int rows)
{
    if ((rows <= 0) || !ops.take_panel()) {
        return false;
    }
    bool ok = true;
    for (int y = 0; ok && (y < height); y += rows) {
        ok = ops.blit(y, std::min(rows, height - y));
    }
    ops.hold_redraws(true);
    ops.give_panel();
    ops.hold_redraws(false);
    return ok;
}

// A window of the screen, corners included.
struct StillRect {
    int x1, y1, x2, y2;
};

// Fills dst (w x n px, row after row) with the screen's rows y to y + n - 1, columns x1 to x1 + w - 1, of the
// picture src (W x H) moved by (ox, oy): the screen's (x, y) shows src's (x - ox, y - oy), and black (0, the same
// in either byte order) where that falls off the picture, which is the strip a shift uncovers at the edge.
inline void shifted_rows(uint16_t *dst, const uint16_t *src, int W, int H, int x1, int w, int y, int n, int ox, int oy)
{
    for (int r = 0; r < n; r++) {
        uint16_t *out = dst + (size_t)r * w;
        int sy = y + r - oy;
        if ((sy < 0) || (sy >= H)) {
            memset(out, 0, (size_t)w * sizeof(uint16_t));
            continue;
        }
        int sx = x1 - ox;  // src's column for out[0]
        int lead = std::clamp(-sx, 0, w);
        int end = std::clamp(W - sx, 0, w);
        if (lead > 0) {
            memset(out, 0, (size_t)lead * sizeof(uint16_t));
        }
        if (end > lead) {
            memcpy(out + lead, src + (size_t)sy * W + sx + lead, (size_t)(end - lead) * sizeof(uint16_t));
        }
        int tail = std::max(lead, end);
        if (tail < w) {
            memset(out + tail, 0, (size_t)(w - tail) * sizeof(uint16_t));
        }
    }
}

// Like send_still, for some windows of the screen: each goes out top to bottom in pieces as tall as the strip
// holds (an even number of rows), all with the panel taken once. ops.blit(rect, y, n) sends rows y to y + n - 1 of
// rect. False when the panel could not be taken or a blit failed.
template <typename Ops>
bool send_still_rects(Ops &ops, const StillRect *rects, int count, int strip_px)
{
    if ((rects == nullptr) || (count <= 0) || (strip_px <= 0) || !ops.take_panel()) {
        return false;
    }
    bool ok = true;
    for (int i = 0; ok && (i < count); i++) {
        const StillRect &r = rects[i];
        int w = r.x2 - r.x1 + 1;
        if ((w <= 0) || (r.y2 < r.y1)) {
            continue;
        }
        int rows = strip_px / w;
        rows = (rows >= 2) ? (rows & ~1) : 1;
        for (int y = r.y1; ok && (y <= r.y2); y += rows) {
            ok = ops.blit(r, y, std::min(rows, r.y2 + 1 - y));
        }
    }
    ops.hold_redraws(true);
    ops.give_panel();
    ops.hold_redraws(false);
    return ok;
}

} // namespace esp_brookesia::apps::video
