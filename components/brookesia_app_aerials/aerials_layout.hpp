#pragma once

namespace esp_brookesia::apps::aerials {

// What shows over the video for the two toggles Show clock and Show title, and the analog step of the mode
// key (clock on, title off).
enum class ClockPlacement {
    NONE,
    CORNER,  // clock and date top right
    CENTER,  // big clock with the full date under it, in the middle
    ANALOG,  // the analog clock (aerials_analog.hpp), nothing else
};

struct Layout {
    ClockPlacement clock;
    bool title;  // title and place bottom left
};

inline Layout layout_for(bool show_clock, bool show_title, bool analog = false)
{
    if (!show_clock) {
        return {ClockPlacement::NONE, show_title};
    }
    if (show_title) {
        return {ClockPlacement::CORNER, true};
    }
    return {analog ? ClockPlacement::ANALOG : ClockPlacement::CENTER, false};
}

// Where the overlay pictures sit on the 480 x 480 screen (picture coordinates, before rotation).
constexpr int LAYOUT_SCREEN = 480;
constexpr int CLOCK_W = 320;   // the corner clock and date, top right: x from LAYOUT_SCREEN - CLOCK_W, y from 0
constexpr int CLOCK_H = 140;
constexpr int CAPTION_H = 112; // the title and place, along the bottom
// The center clock: 160 px Lato Light digits (about 113 px tall) with AM/PM after them, and the full date
// under them. "12:59 PM" is about 465 px wide, so the box takes the full width of the screen.
constexpr int CENTER_W = LAYOUT_SCREEN;
constexpr int CENTER_H = 200;
constexpr int CENTER_X = (LAYOUT_SCREEN - CENTER_W) / 2;
constexpr int CENTER_Y = (LAYOUT_SCREEN - CENTER_H) / 2;

// The pin: its icon (pin_icon.hpp) centered at (PIN_CX, PIN_CY) in the top left corner, inside the glass's
// rounded corner and clear of the corner clock (top right), the center clock and the caption. It shows only
// after a plain tap. Its touch target reaches out to the screen's top and left edges and ends
// PIN_TARGET_HALF px right of and below the icon's center.
constexpr int PIN_CX = 66;
constexpr int PIN_CY = 66;
constexpr int PIN_TARGET_HALF = 40;

struct PinZone {
    int x0;
    int x1;
    int y0;
    int y1;
};

inline PinZone pin_zone()
{
    return {0, PIN_CX + PIN_TARGET_HALF, 0, PIN_CY + PIN_TARGET_HALF};
}

inline bool on_pin(int x, int y)
{
    PinZone z = pin_zone();
    return (x >= z.x0) && (x < z.x1) && (y >= z.y0) && (y < z.y1);
}

// The heart (video favorites, heart_icon.hpp): the pin's picture mirrored into the top right corner, shown and
// hidden with the pin, in every mode but the one with the corner clock and caption, where the corner clock
// holds the top right; there it sits in the bottom right instead (the caption is bottom left). Its touch
// target is the pin's mirrored the same way: from the screen's right edge and its top (or bottom) edge to
// PIN_TARGET_HALF px past the icon's center.
constexpr int HEART_CX = LAYOUT_SCREEN - PIN_CX;
constexpr int HEART_TOP_CY = PIN_CY;
constexpr int HEART_BOTTOM_CY = LAYOUT_SCREEN - PIN_CY;

// True when the heart goes in the bottom right: only beside the corner clock.
inline bool heart_at_bottom(const Layout &l)
{
    return l.clock == ClockPlacement::CORNER;
}

inline int heart_cy(bool bottom)
{
    return bottom ? HEART_BOTTOM_CY : HEART_TOP_CY;
}

inline PinZone heart_zone(bool bottom)
{
    if (bottom) {
        return {HEART_CX - PIN_TARGET_HALF, LAYOUT_SCREEN, HEART_BOTTOM_CY - PIN_TARGET_HALF, LAYOUT_SCREEN};
    }
    return {HEART_CX - PIN_TARGET_HALF, LAYOUT_SCREEN, 0, HEART_TOP_CY + PIN_TARGET_HALF};
}

inline bool on_heart(int x, int y, bool bottom)
{
    PinZone z = heart_zone(bottom);
    return (x >= z.x0) && (x < z.x1) && (y >= z.y0) && (y < z.y1);
}

// The mode's pill: centered, its top at PILL_TOP.
constexpr int PILL_TOP = 360;

} // namespace esp_brookesia::apps::aerials
