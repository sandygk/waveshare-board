#pragma once

#include "lvgl.h"
#include "aerials_text.hpp"

// The LVGL fonts behind aerials_text.hpp's TextFont, for both Aerials Clock and Album Clock.
extern "C" {
extern const lv_font_t aerials_font_clock_80;
extern const lv_font_t aerials_font_clock_160;
extern const lv_font_t aerials_font_20;
extern const lv_font_t aerials_font_26;
extern const lv_font_t aerials_font_32;
extern const lv_font_t aerials_font_analog_39;
}

namespace esp_brookesia::apps::aerials {

inline const lv_font_t *text_font(TextFont font)
{
    switch (font) {
    case TextFont::CLOCK_80:
        return &aerials_font_clock_80;
    case TextFont::CLOCK_160:
        return &aerials_font_clock_160;
    case TextFont::LATO_20:
        return &aerials_font_20;
    case TextFont::LATO_26:
        return &aerials_font_26;
    case TextFont::LATO_32:
        return &aerials_font_32;
    case TextFont::ANALOG_39:
        return &aerials_font_analog_39;
    }
    return &aerials_font_26;
}

inline const lv_font_t *text_font(TextRole role)
{
    return text_font(text_style(role).font);
}

inline FontMetrics text_metrics(TextRole role)
{
    const lv_font_t *f = text_font(role);
    return {(int)f->line_height, (int)f->base_line};
}

} // namespace esp_brookesia::apps::aerials
