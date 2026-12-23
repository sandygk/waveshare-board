#pragma once

// A small software renderer for the host tests: draws a poker::Layout the way the app's LVGL objects do
// (rounded boxes, the 4 bit fonts, the RGB565A8 and A8 pictures), so each state can be saved as a PNG and
// compared with the page's mockups. Not LVGL: close enough to check places and sizes, not every pixel.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <zlib.h>
#include "lvgl.h"
#include "poker_art.hpp"
#include "poker_bubble.hpp"
#include "poker_felt.hpp"
#include "poker_layout.hpp"

namespace render {

struct Canvas {
    int w;
    int h;
    std::vector<float> r, g, b;
    Canvas(int w_, int h_) : w(w_), h(h_), r(w_ * h_), g(w_ * h_), b(w_ * h_) {}

    void put(int x, int y, uint32_t c, float a)
    {
        if ((x < 0) || (y < 0) || (x >= w) || (y >= h) || (a <= 0)) {
            return;
        }
        int i = y * w + x;
        r[i] += (((c >> 16) & 0xff) / 255.0f - r[i]) * a;
        g[i] += (((c >> 8) & 0xff) / 255.0f - g[i]) * a;
        b[i] += ((c & 0xff) / 255.0f - b[i]) * a;
    }

    void put565(int x, int y, uint16_t c, float a)
    {
        uint32_t rgb = ((uint32_t)((c >> 11) * 255 / 31) << 16) | ((uint32_t)(((c >> 5) & 63) * 255 / 63) << 8) |
                       (uint32_t)((c & 31) * 255 / 31);
        put(x, y, rgb, a);
    }
};

// The table as the board makes it: texture is the felt picture decoded to RGB565 (480x480), or empty for the
// plain table the board shows when /sdcard/poker/felt.jpg is missing.
inline void felt(Canvas &cv, const std::vector<uint16_t> &texture)
{
    bool have = (texture.size() == (size_t)(cv.w * cv.h));
    std::vector<uint16_t> px = have ? texture : std::vector<uint16_t>(cv.w * cv.h);
    std::vector<uint16_t> line(poker::felt_scratch_entries(cv.w, cv.h));
    poker::compose_felt(px.data(), cv.w, cv.h, have, poker::FELT_LOOK, line.data());
    for (int y = 0; y < cv.h; y++) {
        for (int x = 0; x < cv.w; x++) {
            int i = y * cv.w + x;
            cv.r[i] = cv.g[i] = cv.b[i] = 0;
            cv.put565(x, y, px[i], 1);
        }
    }
}

// Reads a raw 480x480 RGB565 picture (little endian, as the board's JPEG decoder writes it); empty when missing.
inline std::vector<uint16_t> load_rgb565(const char *path, int w, int h)
{
    std::vector<uint16_t> px;
    FILE *f = (path != nullptr) ? fopen(path, "rb") : nullptr;
    if (f == nullptr) {
        return px;
    }
    px.resize((size_t)w * h);
    size_t got = fread(px.data(), 2, px.size(), f);
    fclose(f);
    if (got != px.size()) {
        px.clear();
    }
    return px;
}

// A rounded rectangle at opacity a; ring > 0 draws only an outline of that width outside the box.
inline void round_rect(Canvas &cv, float x, float y, float w, float h, float rad, uint32_t c, float a, float ring = 0)
{
    const int SS = 4;
    float ox = x - ring;
    float oy = y - ring;
    float ow = w + 2 * ring;
    float oh = h + 2 * ring;
    for (int py = (int)floorf(oy); py < (int)ceilf(oy + oh); py++) {
        for (int px = (int)floorf(ox); px < (int)ceilf(ox + ow); px++) {
            int n = 0;
            for (int sy = 0; sy < SS; sy++) {
                for (int sx = 0; sx < SS; sx++) {
                    float fx = px + (sx + 0.5f) / SS;
                    float fy = py + (sy + 0.5f) / SS;
                    bool in = poker::in_round_rect(fx, fy, ox, oy, ow, oh, rad + ring);
                    if (ring > 0) {
                        in = in && !poker::in_round_rect(fx, fy, x, y, w, h, rad);
                    }
                    n += in;
                }
            }
            cv.put(px, py, c, a * n / (SS * SS));
        }
    }
}

// A ring of width inside a rounded rectangle's edge (the winning cards' gold).
inline void inset_ring(Canvas &cv, float x, float y, float w, float h, float rad, uint32_t c, float width)
{
    const int SS = 4;
    for (int py = (int)floorf(y); py < (int)ceilf(y + h); py++) {
        for (int px = (int)floorf(x); px < (int)ceilf(x + w); px++) {
            int n = 0;
            for (int sy = 0; sy < SS; sy++) {
                for (int sx = 0; sx < SS; sx++) {
                    float fx = px + (sx + 0.5f) / SS;
                    float fy = py + (sy + 0.5f) / SS;
                    n += poker::in_round_rect(fx, fy, x, y, w, h, rad) &&
                         !poker::in_round_rect(fx, fy, x + width, y + width, w - 2 * width, h - 2 * width, rad - width);
                }
            }
            cv.put(px, py, c, (float)n / (SS * SS));
        }
    }
}

inline void text(Canvas &cv, const poker::Fonts &fonts, const poker::TextBox &t, int dx = 0, int dy = 0, int letter = 0)
{
    if (!t.shown) {
        return;
    }
    const lv_font_t *f = fonts.f[t.font];
    const lv_font_fmt_txt_dsc_t *d = (const lv_font_fmt_txt_dsc_t *)f->dsc;
    int pen = t.x + dx;
    int base = t.y + dy + (f->line_height - f->base_line);
    int right = t.clip_w ? t.x + dx + t.clip_w : 100000;
    for (const char *p = t.text; *p;) {
        int gi = poker::glyph_index(f, poker::next_utf8(p));
        if (gi == 0) {
            continue;
        }
        const lv_font_fmt_txt_glyph_dsc_t &g = d->glyph_dsc[gi];
        const uint8_t *bits = d->glyph_bitmap + g.bitmap_index;
        int top = base - g.box_h - g.ofs_y;
        for (int yy = 0; yy < g.box_h; yy++) {
            for (int xx = 0; xx < g.box_w; xx++) {
                int k = yy * g.box_w + xx;
                int v = (k & 1) ? (bits[k >> 1] & 15) : (bits[k >> 1] >> 4);
                int X = pen + g.ofs_x + xx;
                if (X < right) {
                    cv.put(X, top + yy, t.color, v / 15.0f * t.opa / 255.0f);
                }
            }
        }
        pen += ((int)g.adv_w + 8) / 16 + letter;
    }
}

inline void image565a8(Canvas &cv, const uint16_t *rgb, const uint8_t *alpha, int w, int h, int x, int y, float opa)
{
    for (int yy = 0; yy < h; yy++) {
        for (int xx = 0; xx < w; xx++) {
            cv.put565(x + xx, y + yy, rgb[yy * w + xx], opa * alpha[yy * w + xx] / 255.0f);
        }
    }
}

inline void image_a8(Canvas &cv, const uint8_t *a8, int w, int h, int x, int y, uint32_t c, float opa)
{
    for (int yy = 0; yy < h; yy++) {
        for (int xx = 0; xx < w; xx++) {
            cv.put(x + xx, y + yy, c, opa * a8[yy * w + xx] / 255.0f);
        }
    }
}

struct Art {
    std::vector<uint16_t> back_rgb = std::vector<uint16_t>(poker::CARD_W * poker::CARD_H);
    std::vector<uint8_t> back_a = std::vector<uint8_t>(poker::CARD_W * poker::CARD_H);
    std::vector<uint16_t> coin_rgb = std::vector<uint16_t>(poker::CHIP_PIC * poker::CHIP_PIC);
    std::vector<uint8_t> coin_a = std::vector<uint8_t>(poker::CHIP_PIC * poker::CHIP_PIC);
    std::vector<uint8_t> suit[4];
    std::vector<uint8_t> dot = std::vector<uint8_t>(poker::DOT * poker::DOT);

    Art()
    {
        poker::draw_card_back(back_rgb.data(), back_a.data());
        poker::draw_chip(coin_rgb.data(), coin_a.data());
        poker::draw_dot(dot.data());
        for (int s = 0; s < 4; s++) {
            suit[s].resize(poker::suit_width(s, poker::SUIT_H) * poker::SUIT_H);
            poker::draw_suit(s, poker::SUIT_H, suit[s].data());
        }
    }
};

inline void row(Canvas &cv, const poker::Fonts &fonts, const Art &art, const poker::RowBox &r)
{
    text(cv, fonts, r.word_shadow);
    text(cv, fonts, r.word);
    if (r.coin) {
        image565a8(cv, art.coin_rgb.data(), art.coin_a.data(), poker::CHIP_PIC, poker::CHIP_PIC, r.coin_x - poker::CHIP_PAD,
                   r.coin_y - poker::CHIP_PAD, 1);
        text(cv, fonts, r.num_shadow);
        text(cv, fonts, r.num);
    }
}

// Draws the screen in the app's order: felt, tabs, chips, cards, pot, bubbles. Outside the glass goes black.
inline void screen(Canvas &cv, const poker::Fonts &fonts, const Art &art, const poker::Layout &L,
                   const std::vector<uint16_t> &texture = {}, uint32_t dots_t = 200)
{
    using namespace poker;
    felt(cv, texture);
    for (const TabBox &t : L.tabs) {
        if (!t.shown) {
            continue;
        }
        round_rect(cv, t.x, -TAB_RADIUS, t.w, t.h + TAB_RADIUS, TAB_RADIUS, t.bg, t.opa / 255.0f);
        text(cv, fonts, t.label);
    }
    row(cv, fonts, art, L.chips[1]);
    row(cv, fonts, art, L.chips[0]);
    for (const CardBox &c : L.cards) {
        float o = c.v.dim ? DIM_OPA / 255.0f : 1;
        switch (c.v.kind) {
        case CardKind::BACK:
            image565a8(cv, art.back_rgb.data(), art.back_a.data(), CARD_W, CARD_H, c.x, c.y, o);
            break;
        case CardKind::COMM:
            round_rect(cv, c.x, c.y, CARD_W, CARD_H, CARD_RADIUS, COMM_SLOT, COMM_OPA / 255.0f);
            break;
        case CardKind::SLOT:
            round_rect(cv, c.x, c.y, CARD_W, CARD_H, CARD_RADIUS, 0xffffff, 0.3f, 0);
            break;
        case CardKind::FACE: {
            round_rect(cv, c.x, c.y, CARD_W, CARD_H, CARD_RADIUS, 0xffffff, o);
            if (c.v.win) {
                inset_ring(cv, c.x, c.y, CARD_W, CARD_H, CARD_RADIUS, GOLD, WIN_OUTLINE);
            }
            text(cv, fonts, c.rank, c.x, c.y, -1);
            int s = c.v.c.s;
            image_a8(cv, art.suit[s].data(), c.suit_w, SUIT_H, c.x + c.suit_x, c.y + SUIT_TOP,
                     (s == HEARTS || s == DIAMONDS) ? RED_SUIT : INK, o);
            break;
        }
        }
    }
    row(cv, fonts, art, L.pot);
    if (L.banner.shown) {
        std::vector<uint8_t> pic(BANNER_PIC_BYTES);
        draw_banner(fonts, L.banner, pic.data());
        int bw = banner_pic_w(L.banner);
        image565a8(cv, (const uint16_t *)pic.data(), pic.data() + (size_t)bw * BANNER_PIC_H * 2, bw, BANNER_PIC_H,
                   L.banner.x - BANNER_PAD, L.banner.y - BANNER_PAD, 1);
    }
    for (const BubbleBox &b : L.bubbles) {
        if (!b.shown) {
            continue;
        }
        // One picture (box, tail and text), as the app draws it.
        std::vector<uint8_t> pic(BUBBLE_PIC_BYTES);
        BubblePic p = draw_bubble(fonts, b, pic.data());
        image565a8(cv, (const uint16_t *)pic.data(), pic.data() + (size_t)p.w * p.h * 2, p.w, p.h, p.x, p.y, 1);
        if (b.dots) {
            // the dots at frame dots_t of their loop
            for (int i = 0; i < 3; i++) {
                int x;
                int y;
                dot_spot(b, i, &x, &y);
                image_a8(cv, art.dot.data(), DOT, DOT, x, y, DOT_COLOR, dot_opacity(i, dots_t));
            }
        }
    }
    // the glass
    for (int y = 0; y < cv.h; y++) {
        float from_edge = (y < cv.h / 2) ? y + 0.5f : cv.h - y - 0.5f;
        float inset = glass_inset(from_edge);
        for (int x = 0; x < cv.w; x++) {
            if ((x + 0.5f < inset) || (x + 0.5f > cv.w - inset)) {
                int i = y * cv.w + x;
                cv.r[i] = cv.g[i] = cv.b[i] = 0;
            }
        }
    }
}

inline bool write_png(const std::string &path, int w, int h, const std::vector<uint8_t> &rgb)
{
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) {
        return false;
    }
    auto be32 = [](std::vector<uint8_t> &v, uint32_t x) {
        v.push_back(x >> 24);
        v.push_back(x >> 16);
        v.push_back(x >> 8);
        v.push_back(x);
    };
    auto chunk = [&](const char *type, const std::vector<uint8_t> &data) {
        std::vector<uint8_t> c;
        be32(c, (uint32_t)data.size());
        c.insert(c.end(), type, type + 4);
        c.insert(c.end(), data.begin(), data.end());
        uint32_t crc = crc32(0, c.data() + 4, (uInt)(c.size() - 4));
        be32(c, crc);
        fwrite(c.data(), 1, c.size(), f);
    };
    const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    fwrite(sig, 1, 8, f);
    std::vector<uint8_t> ihdr;
    be32(ihdr, w);
    be32(ihdr, h);
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    chunk("IHDR", ihdr);
    std::vector<uint8_t> raw;
    for (int y = 0; y < h; y++) {
        raw.push_back(0);
        raw.insert(raw.end(), rgb.begin() + y * w * 3, rgb.begin() + (y + 1) * w * 3);
    }
    uLongf len = compressBound((uLong)raw.size());
    std::vector<uint8_t> z(len);
    compress2(z.data(), &len, raw.data(), (uLong)raw.size(), 6);
    z.resize(len);
    chunk("IDAT", z);
    chunk("IEND", {});
    fclose(f);
    return true;
}

inline bool save(const Canvas &cv, const std::string &path)
{
    std::vector<uint8_t> rgb(cv.w * cv.h * 3);
    for (int i = 0; i < cv.w * cv.h; i++) {
        auto q = [](float v) {
            int x = (int)(v * 255 + 0.5f);
            return (uint8_t)(x < 0 ? 0 : x > 255 ? 255 : x);
        };
        rgb[i * 3] = q(cv.r[i]);
        rgb[i * 3 + 1] = q(cv.g[i]);
        rgb[i * 3 + 2] = q(cv.b[i]);
    }
    return write_png(path, cv.w, cv.h, rgb);
}

} // namespace render
