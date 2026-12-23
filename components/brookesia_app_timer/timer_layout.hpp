#pragma once

#include "fav_pill.hpp"
#include "heart_icon.hpp"
#include "pin_icon.hpp"
#include "timer_draw.hpp"
#include "timer_logic.hpp"

// Where the Timer's digits and buttons sit on the 480 x 480 screen, apart from the code that draws them so a
// host test can check the layout.

namespace esp_brookesia::apps::timer {

// The digits: 144 px Lato Light (about 104 px tall), centered at y 240, the screen's middle, with room around
// them for the soft shadow. "99:59" is about 369 px wide.
constexpr int DIGITS_MARGIN = 14;
constexpr int DIGITS_TEXT_MAX_W = 369;  // "99:59" with tabular digits
constexpr int DIGITS_W = 398;
constexpr int DIGITS_H = 133;
constexpr int DIGITS_CENTER_Y = SCREEN / 2;
constexpr int DIGITS_X = (SCREEN - DIGITS_W) / 2;
constexpr int DIGITS_CAP = 103;  // Lato's digits reach this far above the baseline at 144 px
constexpr int DIGITS_Y = DIGITS_CENTER_Y - DIGITS_MARGIN - DIGITS_CAP / 2;
constexpr int DIGITS_BASELINE = DIGITS_MARGIN + DIGITS_CAP;
// The five controls on one line, centered between the digits' baseline and the ring's inner edge (the normal
// ring: center line 20 px in, 12 px wide): ‹ − play + ›. Play or pause sits in the middle; the chevrons (24 x 48 px)
// sit far out at the sides, 20 px inside the ringing ring's inner edge (center line 20 px in, 20 px wide); − and +
// sit halfway between a chevron and play, so the five centers are evenly spaced (BTN_STEP_PM apart). Each has a
// touch target BTN_TARGET_W x BTN_TARGET_H around its center, with a small gap between targets where a tap does
// nothing; the chevrons' targets reach out to the screen edges.
constexpr int DIGITS_BOTTOM = DIGITS_Y + DIGITS_BASELINE;
constexpr int RING_INNER_EDGE = SCREEN - 20 - 6;
constexpr int BTN_CIRCLE = 72;  // the row's height for centering it (the play icon has no circle)
constexpr int BTN_CHEV_W_PX = 24;
constexpr int BTN_CHEV_H_PX = 48;
constexpr int BTN_TARGET_W = 76;
constexpr int BTN_TARGET_H = 88;
constexpr int BTN_MARGIN = 10;  // room for the shadow
constexpr int BTN_CHEV_OUTER_X = 20 + 10 + 20;  // the chevron's outer edge: ring inner edge plus 20 px
constexpr int BTN_STEP = SCREEN / 2 - BTN_CHEV_OUTER_X - BTN_CHEV_W_PX / 2;  // the middle's center to a chevron's
constexpr int BTN_STEP_PM = BTN_STEP / 2;  // the middle's center to − or +
constexpr int BTN_CENTER_Y = (DIGITS_BOTTOM + RING_INNER_EDGE) / 2;
constexpr int BTN_PIC_W = 2 * (BTN_STEP + BTN_CHEV_W_PX / 2 + BTN_MARGIN);
constexpr int BTN_PIC_H = BTN_CIRCLE + 2 * BTN_MARGIN;
constexpr int BTN_PIC_X = (SCREEN - BTN_PIC_W) / 2;
constexpr int BTN_PIC_Y = BTN_CENTER_Y - BTN_PIC_H / 2;

// The five controls from left to right.
constexpr Button ROW_BUTTONS[] = {Button::PREV, Button::MINUS, Button::PLAY, Button::PLUS, Button::NEXT};
constexpr int ROW_COUNT = 5;

// How far a control's center is from the screen's middle, in pixels (left is negative).
constexpr int button_offset(Button b)
{
    switch (b) {
    case Button::PREV:
        return -BTN_STEP;
    case Button::MINUS:
        return -BTN_STEP_PM;
    case Button::PLUS:
        return BTN_STEP_PM;
    case Button::NEXT:
        return BTN_STEP;
    default:
        return 0;
    }
}

inline int button_center_x(Button b)
{
    return SCREEN / 2 + button_offset(b);
}

// Where draw_buttons puts the five icons in the buttons' picture (its own coordinates).
inline ButtonsGeom buttons_geom()
{
    float mid = BTN_PIC_W / 2.0f;
    return {mid - BTN_STEP, mid - BTN_STEP_PM, mid, mid + BTN_STEP_PM, mid + BTN_STEP, BTN_PIC_H / 2.0f};
}

// A control's touch target on the screen: x in [x0, x1), y in [y0, y1).
struct HitZone {
    int x0;
    int x1;
    int y0;
    int y1;
};

inline HitZone button_zone(Button b)
{
    int cx = button_center_x(b);
    HitZone z{cx - BTN_TARGET_W / 2, cx + BTN_TARGET_W / 2, BTN_CENTER_Y - BTN_TARGET_H / 2,
              BTN_CENTER_Y + BTN_TARGET_H / 2};
    if (b == Button::PREV) {
        z.x0 = 0;
    } else if (b == Button::NEXT) {
        z.x1 = SCREEN;
    }
    return z;
}

// The pin: its icon centered at (PIN_CX, PIN_CY) in the top left corner, inside the ring's rounded corner
// (center line 20 px in, 56 px radius) and the glass's, shown and hidden with the controls row. Its touch
// target reaches out to the screen's top and left edges and ends PIN_TARGET_HALF px right of and below
// the icon's center, far from the controls row.
constexpr int PIN_CX = 66;
constexpr int PIN_CY = 66;
constexpr int PIN_TARGET_HALF = 40;
constexpr int PIN_PIC_X = PIN_CX - aerials::PIN_PIC / 2;
constexpr int PIN_PIC_Y = PIN_CY - aerials::PIN_PIC / 2;

inline HitZone pin_zone()
{
    return {0, PIN_CX + PIN_TARGET_HALF, 0, PIN_CY + PIN_TARGET_HALF};
}

// The heart (video favorites): the pin mirrored into the top right corner, inside the ring's rounded corner and
// the glass's, shown and hidden with the controls. Nothing else is in that corner (the digits and the controls
// row sit in the middle and below). Its touch target is the pin's mirrored: from the screen's top and right
// edges to PIN_TARGET_HALF px left of and below the icon's center.
constexpr int HEART_CX = SCREEN - PIN_CX;
constexpr int HEART_CY = PIN_CY;
constexpr int HEART_PIC_X = HEART_CX - aerials::PIN_PIC / 2;
constexpr int HEART_PIC_Y = HEART_CY - aerials::PIN_PIC / 2;

inline HitZone heart_zone()
{
    return {HEART_CX - PIN_TARGET_HALF, SCREEN, 0, HEART_CY + PIN_TARGET_HALF};
}

// The mode's pill just above the ring's bottom.
constexpr int PILL_TOP = 400;
constexpr int PILL_PIC_X = (SCREEN - aerials::PILL_PIC_W) / 2;
constexpr int PILL_PIC_Y = PILL_TOP - aerials::PILL_MARGIN;

// The control whose touch target holds (x, y), or NONE (a gap between targets, or off the row).
inline Button button_at(int x, int y)
{
    for (Button b : ROW_BUTTONS) {
        HitZone z = button_zone(b);
        if ((x >= z.x0) && (x < z.x1) && (y >= z.y0) && (y < z.y1)) {
            return b;
        }
    }
    HitZone p = pin_zone();
    if ((x >= p.x0) && (x < p.x1) && (y >= p.y0) && (y < p.y1)) {
        return Button::PIN;
    }
    HitZone h = heart_zone();
    if ((x >= h.x0) && (x < h.x1) && (y >= h.y0) && (y < h.y1)) {
        return Button::HEART;
    }
    return Button::NONE;
}

// A tap that went down at (press) and up at (release): the button it started on, NONE for a swipe or a miss.
inline Button tap_button(int press_x, int press_y, int release_x, int release_y)
{
    if (!is_tap(press_x, press_y, release_x, release_y)) {
        return Button::NONE;
    }
    return button_at(press_x, press_y);
}

// What the middle button shows: the two bars while running, the play triangle otherwise (set, paused, rang).
inline bool middle_shows_pause(TimerState state)
{
    return state == TimerState::RUNNING;
}

} // namespace esp_brookesia::apps::timer
