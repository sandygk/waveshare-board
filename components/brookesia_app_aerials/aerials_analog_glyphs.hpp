#pragma once

#include "lvgl.h"
#include "aerials_analog.hpp"
#include "aerials_text_fonts.hpp"

// The analog clock's numbers from the apps' LVGL fonts, on the board (the host tests read the same font files
// themselves). Both Aerials Clock and Album Clock pass analog_glyph to analog_marks and analog_mark_coverage.

namespace esp_brookesia::apps::aerials {

inline bool analog_glyph(TextFont font, char c, AnalogGlyph *out)
{
    const lv_font_t *f = text_font(font);
    lv_font_glyph_dsc_t g = {};
    if (!lv_font_get_glyph_dsc(f, &g, (uint32_t)(uint8_t)c, 0) || g.is_placeholder) {
        return false;
    }
    const lv_font_fmt_txt_dsc_t *fd = (const lv_font_fmt_txt_dsc_t *)f->dsc;
    const lv_font_fmt_txt_glyph_dsc_t &gd = fd->glyph_dsc[g.gid.index];
    out->adv_16 = (int)gd.adv_w;
    out->box_w = gd.box_w;
    out->box_h = gd.box_h;
    out->ofs_x = gd.ofs_x;
    out->ofs_y = gd.ofs_y;
    out->bits = fd->glyph_bitmap + gd.bitmap_index;
    return true;
}

} // namespace esp_brookesia::apps::aerials
