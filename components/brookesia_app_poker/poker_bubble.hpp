#pragma once

#include <cstdint>
#include <cstring>
#include "poker_art.hpp"
#include "poker_layout.hpp"

// A speech bubble as one picture: the rounded box and its tail as a single shape, with its text, drawn at full
// opacity into RGB565 plus an alpha plane (LVGL's RGB565A8). A faded bubble (the opponent's move from an
// earlier street) then fades as a whole, so where the tail meets the box nothing is drawn twice.
namespace poker {

// The largest bubble picture: the widest box plus the tail, two lines of 20 px text and the padding.
constexpr int BUBBLE_PIC_W = BUBBLE_MAX_W + TAIL_W - 1;
constexpr int BUBBLE_PIC_H = 64;
constexpr size_t BUBBLE_PIC_BYTES = (size_t)BUBBLE_PIC_W * BUBBLE_PIC_H * 3;

struct BubblePic {
    int x = 0;  // where the picture goes on the screen
    int y = 0;
    int w = 0;
    int h = 0;
};

// Where box b's picture goes: from the tail's tip to the box's right edge.
inline BubblePic bubble_pic(const BubbleBox &b)
{
    BubblePic p;
    p.x = b.x - (TAIL_W - 1);
    p.y = b.y;
    p.w = b.w + TAIL_W - 1;
    p.h = (b.h < BUBBLE_PIC_H) ? b.h : BUBBLE_PIC_H;
    return p;
}

// Inside the tail, a triangle pointing left from the box's middle (x, y in the picture)?
inline bool in_tail(float x, float y, float tail_top)
{
    float dy = y - (tail_top + TAIL_H / 2.0f);
    if ((x < 0) || (x > TAIL_W)) {
        return false;
    }
    return (dy < 0 ? -dy : dy) <= x * (TAIL_H / 2.0f) / TAIL_W;
}

// One line of text into the picture (rgb with alpha, stride w), the color over what is there.
inline void bubble_text(const Fonts &fonts, const TextBox &t, int ox, int oy, uint16_t *rgb, int w, int h)
{
    if (!t.shown) {
        return;
    }
    const lv_font_t *f = fonts.f[t.font];
    const lv_font_fmt_txt_dsc_t *d = (const lv_font_fmt_txt_dsc_t *)f->dsc;
    int pen = t.x - ox;
    int base = t.y - oy + (f->line_height - f->base_line);
    int right = t.clip_w ? (t.x - ox + t.clip_w) : w;
    float tr = ((t.color >> 16) & 0xff) / 255.0f;
    float tg = ((t.color >> 8) & 0xff) / 255.0f;
    float tb = (t.color & 0xff) / 255.0f;
    for (const char *p = t.text; *p;) {
        int gi = glyph_index(f, next_utf8(p));
        if (gi == 0) {
            continue;
        }
        const lv_font_fmt_txt_glyph_dsc_t &g = d->glyph_dsc[gi];
        const uint8_t *bits = d->glyph_bitmap + g.bitmap_index;
        int top = base - (int)g.box_h - g.ofs_y;
        for (int yy = 0; yy < (int)g.box_h; yy++) {
            for (int xx = 0; xx < (int)g.box_w; xx++) {
                int k = yy * g.box_w + xx;
                int v = (k & 1) ? (bits[k >> 1] & 15) : (bits[k >> 1] >> 4);
                int X = pen + g.ofs_x + xx;
                int Y = top + yy;
                if ((v == 0) || (X < 0) || (X >= right) || (X >= w) || (Y < 0) || (Y >= h)) {
                    continue;
                }
                float a = v / 15.0f * t.opa / 255.0f;
                uint16_t c = rgb[Y * w + X];
                float r = (c >> 11) / 31.0f;
                float gg = ((c >> 5) & 63) / 63.0f;
                float b = (c & 31) / 31.0f;
                r += (tr - r) * a;
                gg += (tg - gg) * a;
                b += (tb - b) * a;
                rgb[Y * w + X] = (uint16_t)(((int)(r * 31 + 0.5f) << 11) | ((int)(gg * 63 + 0.5f) << 5) | (int)(b * 31 + 0.5f));
            }
        }
        pen += ((int)g.adv_w + 8) >> 4;
    }
}

// Draws bubble b into buf (at least BUBBLE_PIC_BYTES): the RGB565 plane, then the alpha plane, both p.w wide.
inline BubblePic draw_bubble(const Fonts &fonts, const BubbleBox &b, uint8_t *buf)
{
    BubblePic p = bubble_pic(b);
    uint16_t *rgb = (uint16_t *)buf;
    uint8_t *alpha = buf + (size_t)p.w * p.h * 2;
    const int SS = 4;
    const float box_x = TAIL_W - 1;
    const float tail_top = b.h / 2 - TAIL_H / 2;
    uint16_t bg = rgb565(b.bg);
    for (int y = 0; y < p.h; y++) {
        for (int x = 0; x < p.w; x++) {
            int n = 0;
            for (int sy = 0; sy < SS; sy++) {
                for (int sx = 0; sx < SS; sx++) {
                    float fx = x + (sx + 0.5f) / SS;
                    float fy = y + (sy + 0.5f) / SS;
                    n += in_round_rect(fx, fy, box_x, 0, (float)b.w, (float)b.h, BUBBLE_RADIUS) || in_tail(fx, fy, tail_top);
                }
            }
            rgb[y * p.w + x] = bg;
            alpha[y * p.w + x] = (uint8_t)((n * 255 + SS * SS / 2) / (SS * SS));
        }
    }
    for (const TextBox &t : b.line) {
        bubble_text(fonts, t, p.x, p.y, rgb, p.w, p.h);
    }
    bubble_text(fonts, b.sub, p.x, p.y, rgb, p.w, p.h);
    return p;
}

/* ---------- the result banner ---------- */

constexpr int BANNER_PAD = 6;  // room for the soft shadow around the pill
constexpr int BANNER_PIC_H = BANNER_H + 2 * BANNER_PAD;
constexpr size_t BANNER_PIC_BYTES = (size_t)(BANNER_MAX_W + 2 * BANNER_PAD) * BANNER_PIC_H * 3;

// The banner's picture width (its pill plus the shadow's room).
inline int banner_pic_w(const BannerBox &b)
{
    return b.w + 2 * BANNER_PAD;
}

// Draws the banner (the pill, its shadow and the words) into buf: RGB565, then alpha, banner_pic_w(b) wide.
// It goes on the screen at (b.x - BANNER_PAD, b.y - BANNER_PAD).
inline void draw_banner(const Fonts &fonts, const BannerBox &b, uint8_t *buf)
{
    const int W = banner_pic_w(b);
    const int H = BANNER_PIC_H;
    uint16_t *rgb = (uint16_t *)buf;
    uint8_t *alpha = buf + (size_t)W * H * 2;
    const float px0 = BANNER_PAD;
    const float py0 = BANNER_PAD;
    const float rad = b.h / 2.0f;
    auto pill = [&](float x, float y, uint32_t *c) {
        *c = b.bg;
        return round_rect_sdist(x, y, px0, py0, (float)b.w, (float)b.h, rad) <= 0;
    };
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float r;
            float g;
            float bl;
            int n = sample_pixel(pill, (float)x, (float)y, &r, &g, &bl);
            float cover = n / 16.0f;
            // The shadow: the pill 3 px lower, its edge softened over 5 px, at 35 %.
            float sd = round_rect_sdist(x + 0.5f, y + 0.5f, px0, py0 + 3, (float)b.w, (float)b.h, rad);
            float sh = 0.35f * fminf(1, fmaxf(0, (2.5f - sd) / 5));
            float a = cover + sh * (1 - cover);
            int i = y * W + x;
            alpha[i] = (uint8_t)(a * 255 + 0.5f);
            float f = (a > 0) ? cover / a : 0;  // the pill over the black shadow
            rgb[i] = rgb565(((uint32_t)(r * f + 0.5f) << 16) | ((uint32_t)(g * f + 0.5f) << 8) | (uint32_t)(bl * f + 0.5f));
        }
    }
    bubble_text(fonts, b.word, b.x - BANNER_PAD, b.y - BANNER_PAD, rgb, W, H);
}

// The match win's shine (the page's bannerShine, 16.21): a 60 px band of white, brightest (70 %) in its middle and
// slanted like the page's 105 degree gradient, over the pill only, once across in SWEEP_MS. orig is the drawn banner (RGB565 plane);
// rgb gets orig with the band at band_x (its left edge, from the pill's left).
constexpr int SWEEP_W = 60;
constexpr uint32_t SWEEP_MS = 520;
constexpr float SWEEP_PEAK = 0.7f;

inline void banner_sweep(const BannerBox &b, const uint16_t *orig, uint16_t *rgb, float band_x)
{
    const int W = banner_pic_w(b);
    const int H = BANNER_PIC_H;
    memcpy(rgb, orig, (size_t)W * H * 2);
    const float dx = 0.96592583f;  // sin 105
    const float dy = 0.25881905f;  // -cos 105
    const float len = SWEEP_W * dx + b.h * dy;
    int x0 = (int)floorf(band_x) + BANNER_PAD;
    for (int x = (x0 < BANNER_PAD) ? BANNER_PAD : x0; (x < x0 + SWEEP_W + 1) && (x < BANNER_PAD + b.w); x++) {
        for (int y = BANNER_PAD; y < BANNER_PAD + b.h; y++) {
            float sd = round_rect_sdist(x + 0.5f, y + 0.5f, BANNER_PAD, BANNER_PAD, (float)b.w, (float)b.h, b.h / 2.0f);
            float cover = fminf(1, fmaxf(0, 0.5f - sd));
            if (cover <= 0) {
                continue;
            }
            float u = ((x + 0.5f - (band_x + BANNER_PAD + SWEEP_W / 2.0f)) * dx + (y + 0.5f - BANNER_PAD - b.h / 2.0f) * dy) / len + 0.5f;
            float t = 1 - fabsf(2 * u - 1);
            if ((u < 0) || (u > 1) || (x < x0) || (x >= x0 + SWEEP_W)) {
                continue;
            }
            float a = SWEEP_PEAK * t * cover;
            uint16_t c = orig[y * W + x];
            int r = c >> 11;
            int g = (c >> 5) & 63;
            int bl = c & 31;
            r += (int)((31 - r) * a + 0.5f);
            g += (int)((63 - g) * a + 0.5f);
            bl += (int)((31 - bl) * a + 0.5f);
            rgb[y * W + x] = (uint16_t)((r << 11) | (g << 5) | bl);
        }
    }
}

} // namespace poker
