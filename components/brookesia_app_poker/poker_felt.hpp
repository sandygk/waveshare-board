#pragma once

#include <cmath>
#include <cstdint>

// The table: a solid base color, Sandy's felt picture over it, and a dark vignette toward the edges, made once
// into one 480x480 RGB565 picture when Poker opens (no blending per frame). Every value of the look is here;
// tools/make_poker_icon.py reads them from this file, so the launcher icon's background matches the board's.
namespace poker {

enum class Blend : uint8_t { NORMAL, MULTIPLY, SCREEN, OVERLAY };

struct FeltLook {
    uint32_t base;            // FELT_BASE
    float texture_opacity;    // FELT_TEXTURE_OPACITY: 0 hides the picture, 1 is the picture alone
    int blur_px;              // FELT_BLUR_PX: a box blur of the picture first; 0 keeps it sharp
    Blend blend;              // FELT_BLEND
    float vignette_start;     // FELT_VIGNETTE_START: clear out to this fraction of the radius
    float vignette_edge;      // FELT_VIGNETTE_EDGE: black at this opacity at the radius and beyond
};

// Sandy's values (2026-12-03): base #154c29, the felt at 24 % in full color, normal blend, no blur, then a
// radial vignette, clear to 35 % of the radius and black at 37 % at the edge of the ellipse fitted to the screen.
constexpr uint32_t FELT_BASE = 0x154c29;
constexpr float FELT_TEXTURE_OPACITY = 0.24f;
constexpr int FELT_BLUR_PX = 0;
constexpr Blend FELT_BLEND = Blend::NORMAL;
constexpr float FELT_VIGNETTE_START = 0.35f;
constexpr float FELT_VIGNETTE_EDGE = 0.37f;

constexpr FeltLook FELT_LOOK = {FELT_BASE, FELT_TEXTURE_OPACITY, FELT_BLUR_PX, FELT_BLEND, FELT_VIGNETTE_START,
                                FELT_VIGNETTE_EDGE};

// The vignette's black opacity at (x, y) of a w x h picture: 0 inside start, rising evenly to edge at the
// ellipse that touches the picture's sides, edge beyond it (the corners).
inline float vignette_alpha(const FeltLook &look, float x, float y, float w, float h)
{
    float dx = (x - w * 0.5f) / (w * 0.5f);
    float dy = (y - h * 0.5f) / (h * 0.5f);
    float d = sqrtf(dx * dx + dy * dy);
    if (d <= look.vignette_start) {
        return 0;
    }
    float t = (d - look.vignette_start) / (1.0f - look.vignette_start);
    return look.vignette_edge * ((t < 1) ? t : 1);
}

inline float blend_channel(Blend mode, float b, float t)
{
    switch (mode) {
    case Blend::MULTIPLY: return b * t;
    case Blend::SCREEN: return 1 - (1 - b) * (1 - t);
    case Blend::OVERLAY: return (b < 0.5f) ? 2 * b * t : 1 - 2 * (1 - b) * (1 - t);
    default: return t;
    }
}

// A box blur of an RGB565 picture in place, radius r, one row or column at a time through line (w or h
// entries, whichever is larger).
inline void box_blur565(uint16_t *px, int w, int h, int r, uint16_t *line)
{
    if (r <= 0) {
        return;
    }
    for (int pass = 0; pass < 2; pass++) {
        int n = pass ? h : w;
        int lines = pass ? w : h;
        for (int l = 0; l < lines; l++) {
            for (int i = 0; i < n; i++) {
                line[i] = pass ? px[i * w + l] : px[l * w + i];
            }
            for (int i = 0; i < n; i++) {
                int sr = 0;
                int sg = 0;
                int sb = 0;
                int cnt = 0;
                for (int k = i - r; k <= i + r; k++) {
                    if ((k < 0) || (k >= n)) {
                        continue;
                    }
                    uint16_t c = line[k];
                    sr += c >> 11;
                    sg += (c >> 5) & 63;
                    sb += c & 31;
                    cnt++;
                }
                uint16_t v = (uint16_t)(((sr / cnt) << 11) | ((sg / cnt) << 5) | (sb / cnt));
                if (pass) {
                    px[i * w + l] = v;
                } else {
                    px[l * w + i] = v;
                }
            }
        }
    }
}

// 4x4 ordered dither, so the dark vignette does not band in RGB565.
inline float dither_offset(int x, int y)
{
    static const uint8_t B[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    return (B[y & 3][x & 3] + 0.5f) / 16.0f - 0.5f;
}

inline uint16_t pack565(float r, float g, float b, int x, int y)
{
    float d = dither_offset(x, y);
    auto q = [d](float v, int levels) {
        int q = (int)floorf(v * levels + 0.5f + d);
        return (q < 0) ? 0 : (q > levels) ? levels : q;
    };
    return (uint16_t)((q(r, 31) << 11) | (q(g, 63) << 5) | q(b, 31));
}

// The scratch compose_felt needs, in uint16_t entries: a row or column for the blur, or the vignette's table.
constexpr int FELT_LUT_N = 1024;  // the vignette's table: one entry per 1/1024 of the squared radius, out to 2 (the corners)
inline int felt_scratch_entries(int w, int h)
{
    int n = (w > h) ? w : h;
    return (n > 2 * FELT_LUT_N + 1) ? n : 2 * FELT_LUT_N + 1;
}

// The table made in floats, one pixel at a time: the reference compose_felt matches (and the path it takes for
// a blur or a blend other than normal).
inline void compose_felt_reference(uint16_t *px, int w, int h, bool have_texture, const FeltLook &look, uint16_t *line)
{
    float br = ((look.base >> 16) & 0xff) / 255.0f;
    float bg = ((look.base >> 8) & 0xff) / 255.0f;
    float bb = (look.base & 0xff) / 255.0f;
    float o = have_texture ? look.texture_opacity : 0.0f;
    if (have_texture && (look.blur_px > 0)) {
        box_blur565(px, w, h, look.blur_px, line);
    }
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float r = br;
            float g = bg;
            float b = bb;
            if (o > 0) {
                uint16_t c = px[y * w + x];
                float tr = (c >> 11) / 31.0f;
                float tg = ((c >> 5) & 63) / 63.0f;
                float tb = (c & 31) / 31.0f;
                r = br * (1 - o) + blend_channel(look.blend, br, tr) * o;
                g = bg * (1 - o) + blend_channel(look.blend, bg, tg) * o;
                b = bb * (1 - o) + blend_channel(look.blend, bb, tb) * o;
            }
            float k = 1 - vignette_alpha(look, x + 0.5f, y + 0.5f, (float)w, (float)h);
            px[y * w + x] = pack565(r * k, g * k, b * k, x, y);
        }
    }
}

// Makes the table in px (w x h RGB565, LVGL's byte order). With have_texture, px holds the felt picture on
// entry; without it the table is the base color with the vignette. scratch holds felt_scratch_entries(w, h).
// The normal blend with no blur (Sandy's look) runs in integers with the vignette from a table, in one pass
// over the picture (square pictures, as the board's); it matches compose_felt_reference within one step of RGB565
// (test_poker checks it).
inline void compose_felt(uint16_t *px, int w, int h, bool have_texture, const FeltLook &look, uint16_t *scratch)
{
    if ((look.blend != Blend::NORMAL) || (have_texture && (look.blur_px > 0))) {
        compose_felt_reference(px, w, h, have_texture, look, scratch);
        return;
    }
    // The vignette's factor (0..256) by the squared distance from the middle in radii: entry i is d^2 = i / FELT_LUT_N.
    uint16_t *lut = scratch;
    const int N2 = 2 * FELT_LUT_N;
    for (int i = 0; i <= N2; i++) {
        float d = sqrtf((float)i / FELT_LUT_N);
        float a = 0;
        if (d > look.vignette_start) {
            float t = (d - look.vignette_start) / (1.0f - look.vignette_start);
            a = look.vignette_edge * ((t < 1) ? t : 1);
        }
        lut[i] = (uint16_t)((1 - a) * 256 + 0.5f);
    }
    const int br = (look.base >> 16) & 0xff;
    const int bg = (look.base >> 8) & 0xff;
    const int bb = look.base & 0xff;
    const int o = have_texture ? (int)(look.texture_opacity * 256 + 0.5f) : 0;
    const int br_o = br * (256 - o);
    const int bg_o = bg * (256 - o);
    const int bb_o = bb * (256 - o);
    // d^2 in table steps: (X^2 + Y^2) * FELT_LUT_N / (w * h) with X = 2x + 1 - w (twice the distance in pixels).
    const uint64_t scale = ((uint64_t)FELT_LUT_N << 32) / ((uint64_t)w * h);
    static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    for (int y = 0; y < h; y++) {
        int Y = 2 * y + 1 - h;
        uint32_t y2 = (uint32_t)(Y * Y);
        uint16_t *row = px + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            int X = 2 * x + 1 - w;
            uint32_t idx = (uint32_t)(((uint64_t)((uint32_t)(X * X) + y2) * scale) >> 32);
            int k = lut[(idx < (uint32_t)N2) ? idx : N2];
            int r = br_o;
            int g = bg_o;
            int b = bb_o;
            if (o) {
                uint16_t c = row[x];
                int tr = ((c >> 11) * 527 + 23) >> 6;  // 5 and 6 bit channels to 8 bits
                int tg = (((c >> 5) & 63) * 259 + 33) >> 6;
                int tb = ((c & 31) * 527 + 23) >> 6;
                r += tr * o;
                g += tg * o;
                b += tb * o;
            }
            // channel in 8 bits times 256 (the blend), times k / 256 (the vignette): v8 * 256
            int vr = (r * k) >> 8;
            int vg = (g * k) >> 8;
            int vb = (b * k) >> 8;
            int dth = 2 * BAYER[y & 3][x & 3] + 1;  // the ordered dither, in 32nds of a step
            int qr = (vr * 31 + dth * 2040) / 65280;  // floor(v * 31 + (2 * bayer + 1) / 32), v = vr / 65280
            int qg = (vg * 63 + dth * 2040) / 65280;
            int qb = (vb * 31 + dth * 2040) / 65280;
            row[x] = (uint16_t)(((qr > 31 ? 31 : qr) << 11) | ((qg > 63 ? 63 : qg) << 5) | (qb > 31 ? 31 : qb));
        }
    }
}

} // namespace poker
