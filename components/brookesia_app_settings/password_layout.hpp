#pragma once

namespace password_layout {

struct Rect {
    int x;
    int y;
    int w;
    int h;
};

constexpr int SCREEN_CORNER_RADIUS = 64;
constexpr int SIDE_INSET = 32;
constexpr int BOTTOM_INSET = 24;
constexpr int MIN_HEIGHT = 160;

inline Rect keyboard_rect(int page_w, int page_h, int top)
{
    const int bottom = page_h - BOTTOM_INSET;
    int h = bottom - top;
    if (h < MIN_HEIGHT) {
        h = MIN_HEIGHT;
    }
    return {SIDE_INSET, bottom - h, page_w - SIDE_INSET * 2, h};
}

inline bool point_visible(int x, int y, int screen_w, int screen_h, int r)
{
    if ((x < 0) || (y < 0) || (x >= screen_w) || (y >= screen_h)) {
        return false;
    }
    const int cx = (x < r) ? r : ((x >= screen_w - r) ? screen_w - 1 - r : x);
    const int cy = (y < r) ? r : ((y >= screen_h - r) ? screen_h - 1 - r : y);
    const long dx = x - cx;
    const long dy = y - cy;
    return dx * dx + dy * dy <= (long)r * r;
}

inline bool rect_visible(const Rect &rect, int screen_w, int screen_h, int r)
{
    const int right = rect.x + rect.w - 1;
    const int bottom = rect.y + rect.h - 1;
    return point_visible(rect.x, rect.y, screen_w, screen_h, r) &&
           point_visible(right, rect.y, screen_w, screen_h, r) &&
           point_visible(rect.x, bottom, screen_w, screen_h, r) &&
           point_visible(right, bottom, screen_w, screen_h, r);
}

} // namespace password_layout
