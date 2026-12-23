#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include "lvgl.h"
#include "heart_icon.hpp"

// The pill that says the favorites mode for FAV_PILL_SHOW_MS after it changes, in Aerials and the Timer,
// drawn without LVGL so a host test can render it: white, fully rounded, with dark Lato Bold 22 px text,
// "Favorites only" after a small filled dark heart (a shape, not a font glyph), or "All videos", over a
// soft shadow (CSS 0 2px 8px #0007, as in Sandy's mockup). Centered horizontally.

extern "C" {
extern const lv_font_t aerials_font_bold_22;
}

namespace esp_brookesia::apps::aerials {

enum class PillText {
    FAVORITES_ONLY,
    ALL_VIDEOS,
};

constexpr const char *PILL_FAVORITES_TEXT = "Favorites only";
constexpr const char *PILL_ALL_TEXT = "All videos";

constexpr int PILL_H = 43;            // the 27 px line and 8 px above and below
constexpr int PILL_PAD_X = 18;
constexpr int PILL_PAD_Y = 8;
constexpr int PILL_HEART_BOX = 22;    // the heart's box (the 24 px grid at 22/24), then a gap before the text
constexpr int PILL_HEART_GAP = 8;
constexpr uint8_t PILL_TEXT_GRAY = 0x1A;
constexpr float PILL_SHADOW_ALPHA = 0x77 / 255.0f;
constexpr float PILL_SHADOW_SIGMA = 4.0f;  // an 8 px CSS blur
constexpr int PILL_SHADOW_DY = 2;
constexpr int PILL_MARGIN = 12;       // room round the pill for its shadow
// The picture: the widest pill ("Favorites only", 205 px) with its margins; both pills use it, so its block
// is the same size whichever shows.
constexpr int PILL_PIC_W = 230;
constexpr int PILL_PIC_H = PILL_H + 2 * PILL_MARGIN + PILL_SHADOW_DY;

// One glyph of a 4 bit LVGL font as tools/make_font.py writes it (plain bitmaps, rows packed, high nibble first).
struct PillGlyph {
    int adv_16 = 0;
    int box_w = 0;
    int box_h = 0;
    int ofs_x = 0;
    int ofs_y = 0;  // the box's bottom above the baseline
    const uint8_t *bits = nullptr;
};

// Reads a glyph straight from the font's tables (format 0 tiny cmaps only), with no LVGL call.
inline bool pill_glyph(const lv_font_t *font, char c, PillGlyph *out)
{
    const lv_font_fmt_txt_dsc_t *fd = (const lv_font_fmt_txt_dsc_t *)font->dsc;
    uint32_t code = (uint8_t)c;
    for (int i = 0; i < (int)fd->cmap_num; i++) {
        const lv_font_fmt_txt_cmap_t &cm = fd->cmaps[i];
        if ((code < cm.range_start) || (code >= cm.range_start + cm.range_length)) {
            continue;
        }
        const lv_font_fmt_txt_glyph_dsc_t &gd = fd->glyph_dsc[cm.glyph_id_start + (code - cm.range_start)];
        out->adv_16 = (int)gd.adv_w;
        out->box_w = (int)gd.box_w;
        out->box_h = (int)gd.box_h;
        out->ofs_x = (int)gd.ofs_x;
        out->ofs_y = (int)gd.ofs_y;
        out->bits = (const uint8_t *)fd->glyph_bitmap + gd.bitmap_index;
        return true;
    }
    return false;
}

inline int pill_text_width_16(const lv_font_t *font, const char *text)
{
    int adv = 0;
    for (const char *p = text; *p != '\0'; p++) {
        PillGlyph g;
        if (pill_glyph(font, *p, &g)) {
            adv += g.adv_16;
        }
    }
    return adv;
}

// The pill's width (without its shadow's margins).
inline int pill_width(PillText which, const lv_font_t *font = &aerials_font_bold_22)
{
    bool fav = (which == PillText::FAVORITES_ONLY);
    int text_w = (pill_text_width_16(font, fav ? PILL_FAVORITES_TEXT : PILL_ALL_TEXT) + 15) / 16;
    return text_w + 2 * PILL_PAD_X + (fav ? PILL_HEART_BOX + PILL_HEART_GAP : 0);
}

// Signed distance from (px, py) to a fully rounded box (x0, y0, w, h): negative inside.
inline float pill_sdf(float px, float py, float x0, float y0, float w, float h)
{
    float r = h / 2.0f;
    float cy = y0 + r;
    float ax = x0 + r;
    float bx = x0 + w - r;
    float qx = (px < ax) ? ax : ((px > bx) ? bx : px);
    return hypotf(px - qx, py - cy) - r;
}

// Draws the pill into a PILL_PIC_W x PILL_PIC_H picture in the player's overlay format (native RGB565, alpha
// 0..alpha_max, the per row spans). The alpha plane holds the text's coverage while it draws.
inline void draw_fav_pill(PillText which, uint16_t *color, uint8_t *alpha, uint16_t *span, int alpha_max,
                          const lv_font_t *font = &aerials_font_bold_22)
{
    const int W = PILL_PIC_W;
    const int H = PILL_PIC_H;
    memset(color, 0, sizeof(uint16_t) * W * H);
    memset(alpha, 0, (size_t)W * H);
    const bool fav = (which == PillText::FAVORITES_ONLY);
    const int pw = pill_width(which, font);
    const float px0 = (float)((W - pw) / 2);
    const float py0 = (float)PILL_MARGIN;
    // The dark parts' coverage, 0..255: the heart, then the text.
    int pen_x = (int)px0 + PILL_PAD_X;
    if (fav) {
        const float s = PILL_HEART_BOX / 24.0f;
        HeartPx h = heart_px_at((float)pen_x, py0 + (PILL_H - PILL_HEART_BOX) / 2.0f, s, s);
        for (int row = (int)h.y0 - 1; row <= (int)h.y1 + 1; row++) {
            for (int col = (int)h.x0 - 1; col <= (int)h.x1 + 1; col++) {
                if ((row < 0) || (row >= H) || (col < 0) || (col >= W)) {
                    continue;
                }
                float c = heart_fill_cover(h, col + 0.5f, row + 0.5f);
                alpha[(size_t)row * W + col] = (uint8_t)(c * 255.0f + 0.5f);
            }
        }
        pen_x += PILL_HEART_BOX + PILL_HEART_GAP;
    }
    const int baseline = (int)py0 + PILL_PAD_Y + (int)(font->line_height - font->base_line);
    int pen_16 = pen_x * 16;
    for (const char *p = fav ? PILL_FAVORITES_TEXT : PILL_ALL_TEXT; *p != '\0'; p++) {
        PillGlyph g;
        if (!pill_glyph(font, *p, &g)) {
            continue;
        }
        int gx = (pen_16 + 8) / 16 + g.ofs_x;
        int gy = baseline - (g.ofs_y + g.box_h);
        for (int row = 0; row < g.box_h; row++) {
            int y = gy + row;
            for (int col = 0; col < g.box_w; col++) {
                int x = gx + col;
                if ((x < 0) || (x >= W) || (y < 0) || (y >= H)) {
                    continue;
                }
                size_t i = (size_t)row * g.box_w + col;
                int v = ((g.bits[i / 2] >> ((i & 1) ? 0 : 4)) & 0x0F) * 17;
                uint8_t &a = alpha[(size_t)y * W + x];
                if (v > a) {
                    a = (uint8_t)v;
                }
            }
        }
        pen_16 += g.adv_16;
    }
    // The white pill over its shadow, the dark parts on the pill.
    const float k = 1.0f / (PILL_SHADOW_SIGMA * 1.41421356f);
    for (int row = 0; row < H; row++) {
        float y = row + 0.5f;
        int first = W;
        int end = 0;
        for (int col = 0; col < W; col++) {
            float x = col + 0.5f;
            size_t i = (size_t)row * W + col;
            float dark = alpha[i] / 255.0f;
            float cover = pin_clamp01(0.5f - pill_sdf(x, y, px0, py0, (float)pw, (float)PILL_H));
            float ds = pill_sdf(x, y - PILL_SHADOW_DY, px0, py0, (float)pw, (float)PILL_H);
            float shadow = PILL_SHADOW_ALPHA * 0.5f * erfcf(ds * k);
            float a = cover + shadow * (1.0f - cover);
            int ai = (int)(a * alpha_max + 0.5f);
            if (ai <= 0) {
                alpha[i] = 0;
                continue;
            }
            float gray = (255.0f * (1.0f - dark) + PILL_TEXT_GRAY * dark) * cover / a;
            int g = (int)(gray + 0.5f);
            g = (g < 0) ? 0 : ((g > 255) ? 255 : g);
            color[i] = (uint16_t)(((g >> 3) << 11) | ((g >> 2) << 5) | (g >> 3));
            alpha[i] = (uint8_t)((ai > alpha_max) ? alpha_max : ai);
            if (col < first) {
                first = col;
            }
            end = col + 1;
        }
        if (span != nullptr) {
            span[2 * row] = (uint16_t)((first < end) ? first : 0);
            span[2 * row + 1] = (uint16_t)end;
        }
    }
}

} // namespace esp_brookesia::apps::aerials
