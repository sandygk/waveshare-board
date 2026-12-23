#pragma once

#include <cstdint>

namespace esp_brookesia::apps::aerials {

// The clock, date and title text over the picture, one set for both Aerials Clock (over the video) and Album
// Clock (over the photos): which font and opacity each piece of text has, its shadow, and where it sits on
// the 480 x 480 screen in each mode. Both apps read only these, so the two can not drift apart; test_photos
// checks the values and the places, and that neither app keeps opacities of its own.
constexpr int TEXT_SCREEN = 480;
constexpr int TEXT_MARGIN = 24;  // keeps text clear of the round corners
constexpr uint32_t TEXT_COLOR = 0xFFFFFF;
// Each label has a soft dark copy this far right and down, so light text stays readable on bright sky.
constexpr uint32_t SHADOW_COLOR = 0x000000;
constexpr uint8_t OPA_SHADOW = 96;
constexpr int SHADOW_DX = 1;
constexpr int SHADOW_DY = 2;

// The fonts, Lato: the clock digits in Lato Light. aerials_text_fonts.hpp maps them to the LVGL fonts.
enum class TextFont {
    CLOCK_80,
    CLOCK_160,
    LATO_20,
    LATO_26,
    LATO_32,
    ANALOG_39,  // the analog clock's numbers: Lato SemiBold 39 px, digits and the colon
};

enum class TextRole {
    CORNER_TIME,  // the corner clock (clock and title), top right
    CORNER_AMPM,
    CORNER_DATE,
    CENTER_TIME,  // the center clock (clock only)
    CENTER_AMPM,
    CENTER_DATE,
    TITLE,        // bottom left: the video's title, the photo's date
    PLACE,        // Aerials only: the video's place, after or under the title
};

struct TextStyle {
    TextFont font;
    uint8_t opa;  // the text's opacity, 0..255; the shadow is OPA_SHADOW
};

constexpr uint8_t OPA_TEXT_100 = 255;
constexpr uint8_t OPA_TEXT_80 = 204;
constexpr uint8_t OPA_TEXT_78 = 199;
constexpr uint8_t OPA_TEXT_60 = 153;

constexpr TextStyle text_style(TextRole role)
{
    switch (role) {
    case TextRole::CORNER_TIME:
        return {TextFont::CLOCK_80, OPA_TEXT_78};
    case TextRole::CORNER_AMPM:
        return {TextFont::LATO_26, OPA_TEXT_60};
    case TextRole::CORNER_DATE:
        return {TextFont::LATO_26, OPA_TEXT_60};
    case TextRole::CENTER_TIME:
        return {TextFont::CLOCK_160, OPA_TEXT_100};
    case TextRole::CENTER_AMPM:
        return {TextFont::LATO_32, OPA_TEXT_80};
    case TextRole::CENTER_DATE:
        return {TextFont::LATO_32, OPA_TEXT_80};
    case TextRole::TITLE:
        return {TextFont::LATO_26, OPA_TEXT_78};
    case TextRole::PLACE:
        return {TextFont::LATO_20, OPA_TEXT_60};
    }
    return {TextFont::LATO_26, OPA_TEXT_78};
}

struct FontMetrics {
    int line_height;
    int base_line;
};

// A label's top left corner on the screen. A label's text sits on its baseline, line_height - base_line
// below the label's top, as LVGL draws it.
struct Spot {
    int x;
    int y;
};

// The corner clock, top right: the time with AM/PM after it, the short date under them, all right aligned
// at the margin, AM/PM on the time's baseline.
struct CornerClock {
    Spot time;
    Spot ampm;
    Spot date;
};

constexpr int CORNER_AMPM_GAP = 5;
constexpr int CORNER_DATE_GAP = 12;  // the date's top under the time's baseline
constexpr int CORNER_DIGITS_DROP = 21;  // Lato's digits start about this far below the 80 px label's top

inline CornerClock corner_clock(FontMetrics time, FontMetrics ampm, int time_w, int ampm_w, int date_w)
{
    int top = TEXT_MARGIN - CORNER_DIGITS_DROP;
    int baseline = top + (time.line_height - time.base_line);
    int right = TEXT_SCREEN - TEXT_MARGIN;
    CornerClock c;
    c.ampm = {right - ampm_w, baseline - (ampm.line_height - ampm.base_line)};
    c.time = {right - ampm_w - CORNER_AMPM_GAP - time_w, top};
    c.date = {right - date_w, baseline + CORNER_DATE_GAP};
    return c;
}

// The center clock: the time with AM/PM after it, centered together in a band in the middle of the screen,
// baselines aligned, and the full date centered under them.
struct CenterClock {
    Spot time;
    Spot ampm;
    Spot date;
};

constexpr int CENTER_BAND_H = 200;
constexpr int CENTER_BAND_Y = (TEXT_SCREEN - CENTER_BAND_H) / 2;
constexpr int CENTER_AMPM_GAP = 6;
constexpr int CENTER_DATE_GAP = 14;
constexpr int CENTER_DIGITS_TOP = 10;   // the digits' top inside the band
constexpr int CENTER_DIGITS_DROP = 44;  // Lato's digits start about this far below the 160 px label's top

inline CenterClock center_clock(FontMetrics time, FontMetrics ampm, int time_w, int ampm_w, int date_w)
{
    int top = CENTER_BAND_Y + CENTER_DIGITS_TOP - CENTER_DIGITS_DROP;
    int baseline = top + (time.line_height - time.base_line);
    int left = (TEXT_SCREEN - (time_w + CENTER_AMPM_GAP + ampm_w)) / 2;
    CenterClock c;
    c.time = {left, top};
    c.ampm = {left + time_w + CENTER_AMPM_GAP, baseline - (ampm.line_height - ampm.base_line)};
    c.date = {(TEXT_SCREEN - date_w) / 2, baseline + CENTER_DATE_GAP};
    return c;
}

// A one line title at the bottom left, its label as wide as the screen less both margins.
constexpr int TITLE_MAX_W = TEXT_SCREEN - 2 * TEXT_MARGIN;

inline Spot title_spot(FontMetrics title)
{
    return {TEXT_MARGIN, TEXT_SCREEN - TEXT_MARGIN - title.line_height};
}

} // namespace esp_brookesia::apps::aerials
